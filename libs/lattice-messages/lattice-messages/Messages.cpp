#include <lattice-messages/Messages.hpp>

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Lattice {
namespace {

struct SubscriptionEntry {
  Message::Sink sink;
  MessageFilter filter{};
};

struct BusState {
  std::mutex mutex;
  std::unordered_map<Message::SinkId, SubscriptionEntry> sinks;
  Message::SinkId nextSinkId = 1;
  std::atomic<uint64_t> nextMessageId{1};
  std::atomic<uint64_t> nextScopeId{1};
  std::atomic<size_t> subscriberCount{0};
  // Three packed 8-bit level masks indexed by MessageKind (Event=0, Begin=1,
  // End=2).
  std::atomic<uint32_t> activeMask{0};
};

BusState &bus() {
  static BusState state;
  return state;
}

uint32_t packFilterMask(MessageFilter filter) noexcept {
  const uint32_t levelBits = static_cast<uint32_t>(filter.levels) & 0x7Fu;
  if (levelBits == 0)
    return 0;
  uint32_t packed = 0;
  if ((filter.kinds & MessageKindMask::Event) != MessageKindMask::None)
    packed |= levelBits;
  if ((filter.kinds & MessageKindMask::ScopeBegin) != MessageKindMask::None)
    packed |= levelBits << 8u;
  if ((filter.kinds & MessageKindMask::ScopeEnd) != MessageKindMask::None)
    packed |= levelBits << 16u;
  return packed;
}

void recomputeActiveMask(BusState &state) noexcept {
  uint32_t mask = 0;
  for (const auto &[_, entry] : state.sinks)
    mask |= packFilterMask(entry.filter);
  state.activeMask.store(mask, std::memory_order_release);
}

// Local to the function: a shared library cannot portably export thread_local
// variables.
std::vector<uint64_t> &scopeStack() {
  thread_local std::vector<uint64_t> stack;
  return stack;
}

void removeScopeFromStack(uint64_t scopeId) noexcept {
  auto &stack = scopeStack();
  for (size_t i = stack.size(); i-- > 0;) {
    if (stack[i] == scopeId) {
      stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(i));
      return;
    }
  }
}

} // namespace

namespace detail {

uint64_t reserveMessageId() noexcept {
  return bus().nextMessageId.fetch_add(1, std::memory_order_relaxed);
}

} // namespace detail

Message::SinkId Message::subscribe(Sink sink, MessageFilter filter) {
  if (!sink)
    return 0;
  auto &state = bus();
  std::lock_guard lock(state.mutex);
  const SinkId id = state.nextSinkId++;
  state.sinks.emplace(id, SubscriptionEntry{std::move(sink), filter});
  state.subscriberCount.store(state.sinks.size(), std::memory_order_release);
  recomputeActiveMask(state);
  return id;
}

void Message::setFilter(SinkId id, MessageFilter filter) {
  if (id == 0)
    return;
  auto &state = bus();
  std::lock_guard lock(state.mutex);
  if (const auto it = state.sinks.find(id); it != state.sinks.end()) {
    it->second.filter = filter;
    recomputeActiveMask(state);
  }
}

void Message::unsubscribe(SinkId id) {
  if (id == 0)
    return;
  auto &state = bus();
  std::lock_guard lock(state.mutex);
  if (state.sinks.erase(id) > 0) {
    state.subscriberCount.store(state.sinks.size(), std::memory_order_release);
    recomputeActiveMask(state);
  }
}

bool Message::hasSubscribers() noexcept {
  return bus().subscriberCount.load(std::memory_order_acquire) != 0;
}

bool Message::hasSubscribers(MessageLevel level, MessageKind kind) noexcept {
  const auto levelIdx = static_cast<uint8_t>(level);
  const auto kindIdx = static_cast<uint8_t>(kind);
  if (levelIdx >= 7 || kindIdx >= 3)
    return false;
  const uint32_t bit = 1u << (kindIdx * 8u + levelIdx);
  return (bus().activeMask.load(std::memory_order_acquire) & bit) != 0;
}

uint64_t Message::currentScope() noexcept {
  const auto &stack = scopeStack();
  return stack.empty() ? 0 : stack.back();
}

uint64_t Message::emit(Message message) {
  auto &state = bus();
  if (message.id == 0)
    message.id = state.nextMessageId.fetch_add(1, std::memory_order_relaxed);
  if (!hasSubscribers(message.level, message.kind))
    return message.id;

  if (message.time == std::chrono::system_clock::time_point{})
    message.time = std::chrono::system_clock::now();
  if (message.scopeId == 0)
    message.scopeId = currentScope();

  std::vector<Sink> sinks;
  {
    std::lock_guard lock(state.mutex);
    if (state.sinks.empty())
      return message.id;
    sinks.reserve(state.sinks.size());
    for (const auto &[_, entry] : state.sinks)
      if (entry.filter.matches(message.level, message.kind))
        sinks.push_back(entry.sink);
  }
  for (const auto &sink : sinks)
    sink(message);
  return message.id;
}

uint64_t Message::emit(MessageLevel level, std::string_view source,
                       std::string_view text) {
  return emit(Message{.level = level, .source = source, .text = text});
}

uint64_t Message::exception(const ExceptionBase &error, std::string_view code) {
  return emit(Message{
      .level = MessageLevel::Exception,
      .source = error.tag(),
      .text = error.what(),
      .code = code,
      .location = error.source(),
      .hasLocation = true,
  });
}

uint64_t Message::exception(std::string_view fallbackSource,
                            const std::exception &error,
                            std::string_view code) {
  if (const auto *base = dynamic_cast<const ExceptionBase *>(&error)) {
    return emit(Message{
        .level = MessageLevel::Exception,
        .source = base->tag().empty() ? fallbackSource : base->tag(),
        .text = base->what(),
        .code = code,
        .location = base->source(),
        .hasLocation = true,
    });
  }
  return emit(Message{
      .level = MessageLevel::Exception,
      .source = fallbackSource,
      .text = error.what(),
      .code = code,
  });
}

MessageSubscription::MessageSubscription(Message::Sink sink,
                                         MessageFilter filter)
    : id_(Message::subscribe(std::move(sink), filter)) {}

MessageSubscription::MessageSubscription(MessageSubscription &&other) noexcept
    : id_(std::exchange(other.id_, 0)) {}

MessageSubscription &
MessageSubscription::operator=(MessageSubscription &&other) noexcept {
  if (this != &other) {
    reset();
    id_ = std::exchange(other.id_, 0);
  }
  return *this;
}

MessageSubscription::~MessageSubscription() { reset(); }

void MessageSubscription::setFilter(MessageFilter filter) {
  if (id_ != 0)
    Message::setFilter(id_, filter);
}

void MessageSubscription::reset() {
  if (id_ != 0) {
    Message::unsubscribe(id_);
    id_ = 0;
  }
}

MessageScope::MessageScope(std::string_view source, std::string_view text)
    : source_(source),
      scopeId_(bus().nextScopeId.fetch_add(1, std::memory_order_relaxed)),
      parentScopeId_(Message::currentScope()), startTime_(Clock::now()),
      active_(true) {
  scopeStack().push_back(scopeId_);
  Message::emit(Message{
      .level = MessageLevel::Action,
      .kind = MessageKind::ScopeBegin,
      .source = source_,
      .text = text,
      .scopeId = scopeId_,
      .parentScopeId = parentScopeId_,
  });
}

MessageScope::MessageScope(MessageScope &&other) noexcept
    : source_(std::move(other.source_)),
      scopeId_(std::exchange(other.scopeId_, 0)),
      parentScopeId_(std::exchange(other.parentScopeId_, 0)),
      startTime_(other.startTime_),
      active_(std::exchange(other.active_, false)) {}

MessageScope &MessageScope::operator=(MessageScope &&other) noexcept {
  if (this != &other) {
    if (active_)
      fail("aborted");
    source_ = std::move(other.source_);
    scopeId_ = std::exchange(other.scopeId_, 0);
    parentScopeId_ = std::exchange(other.parentScopeId_, 0);
    startTime_ = other.startTime_;
    active_ = std::exchange(other.active_, false);
  }
  return *this;
}

MessageScope::~MessageScope() {
  if (active_)
    fail("aborted");
}

void MessageScope::finish(std::string_view text) {
  if (!active_)
    return;
  close(MessageLevel::Ok, text, {}, {}, false);
}

void MessageScope::fail(std::string_view text) {
  if (!active_)
    return;
  close(MessageLevel::Exception, text, {}, {}, false);
}

void MessageScope::fail(const ExceptionBase &error, std::string_view code) {
  if (!active_)
    return;
  close(MessageLevel::Exception, error.what(), code, error.source(), true);
}

void MessageScope::cancel() noexcept {
  if (!active_)
    return;
  removeScopeFromStack(scopeId_);
  active_ = false;
}

void MessageScope::close(MessageLevel level, std::string_view text,
                         std::string_view code, std::source_location location,
                         bool hasLocation) {
  const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                           Clock::now() - startTime_)
                           .count();
  removeScopeFromStack(scopeId_);
  active_ = false;
  Message::emit(Message{
      .level = level,
      .kind = MessageKind::ScopeEnd,
      .source = source_,
      .text = text,
      .code = code,
      .location = location,
      .scopeId = scopeId_,
      .parentScopeId = parentScopeId_,
      .elapsedUs = elapsed > 0 ? static_cast<uint64_t>(elapsed) : 0,
      .hasLocation = hasLocation,
  });
}

} // namespace Lattice
