#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <lattice-logger/Logger.hpp>

namespace {

struct ForwardingMatch {
  bool active = false;
  Lattice::MessageLevel level = Lattice::MessageLevel::Info;
  std::string_view source;
  std::string_view text;
};

// Local to functions: shared libraries cannot portably export thread_local
// data.
ForwardingMatch &forwardingMatch() {
  thread_local ForwardingMatch match;
  return match;
}

std::vector<uint64_t> &activeMessageScopes() {
  thread_local std::vector<uint64_t> scopes;
  return scopes;
}

Level mapMessageLevel(Lattice::MessageLevel level) noexcept {
  switch (level) {
  case Lattice::MessageLevel::Trace:
  case Lattice::MessageLevel::Info:
    return Level::Info;
  case Lattice::MessageLevel::Ok:
    return Level::Ok;
  case Lattice::MessageLevel::Action:
    return Level::Action;
  case Lattice::MessageLevel::Warning:
    return Level::Warning;
  case Lattice::MessageLevel::Error:
    return Level::Error;
  case Lattice::MessageLevel::Exception:
    return Level::Exception;
  }
  return Level::Info;
}

std::optional<Lattice::MessageLevel> mapLogLevel(Level level) noexcept {
  switch (level) {
  case Level::Ok:
    return Lattice::MessageLevel::Ok;
  case Level::Action:
    return Lattice::MessageLevel::Action;
  case Level::Info:
    return Lattice::MessageLevel::Info;
  case Level::Warning:
    return Lattice::MessageLevel::Warning;
  case Level::Error:
    return Lattice::MessageLevel::Error;
  case Level::Exception:
    return Lattice::MessageLevel::Exception;
  case Level::Message:
  case Level::Blank:
    return std::nullopt;
  }
  return std::nullopt;
}

TextFormatter plainBody(std::string_view text, std::string_view code = {}) {
  TextFormatter body;
  body.append(text);
  if (!code.empty())
    body += TextFormatter::format(" <mut2>[{}]</>",
                                  Lattice::TextMarkup::escape(code));
  return body;
}

TextFormatter formatMessageLine(Level level, std::string_view source,
                                const TextFormatter &body) {
  if (source.empty())
    return body;
  return Logger::line(level, source, body);
}

bool consumeMatchingScope(uint64_t scopeId) noexcept {
  auto &scopes = activeMessageScopes();
  if (!scopes.empty() && scopes.back() == scopeId) {
    scopes.pop_back();
    return true;
  }
  for (size_t i = scopes.size(); i-- > 0;) {
    if (scopes[i] == scopeId) {
      scopes.erase(scopes.begin() + static_cast<std::ptrdiff_t>(i));
      return false;
    }
  }
  return false;
}

void handleMessage(const Lattice::Message &msg) {
  auto &match = forwardingMatch();
  if (match.active && msg.kind == Lattice::MessageKind::Event &&
      msg.level == match.level && msg.source == match.source &&
      msg.text == match.text && msg.code.empty() && !msg.hasLocation) {
    match.active = false;
    return;
  }

  auto &log = LogSystem::current();
  const Level level = mapMessageLevel(msg.level);

  switch (msg.kind) {
  case Lattice::MessageKind::Event: {
    const TextFormatter body = plainBody(msg.text, msg.code);
    log.print(level, formatMessageLine(level, msg.source, body), false);
    return;
  }
  case Lattice::MessageKind::ScopeBegin: {
    const TextFormatter body = plainBody(msg.text, msg.code);
    if (log.scopeDepth() < LoggerImpl::MaxScopes) {
      activeMessageScopes().push_back(msg.scopeId);
      log.pushScope(log.currentOrDefault(), log.defaultMaxDepth());
      log.printBlank();
      log.print(Level::Action,
                formatMessageLine(Level::Action, msg.source, body), false);
      log.addDepth(1);
    } else {
      log.print(Level::Action,
                formatMessageLine(Level::Action, msg.source, body), false);
    }
    return;
  }
  case Lattice::MessageKind::ScopeEnd: {
    const bool matchedTop = consumeMatchingScope(msg.scopeId);
    TextFormatter finish = plainBody(msg.text, msg.code);
    if (matchedTop && log.scopeDepth() != 0) {
      const bool success = (level == Level::Ok);
      if (LogModes::shouldAnnotateWarn(log.currentScopeMode(), success,
                                       log.currentHadProblem())) {
        finish += TextFormatter::format(" <wrn>(warn)</>");
      }
      finish += TextFormatter::format("<mut2> ({} us)</>", msg.elapsedUs);
      log.addDepth(static_cast<size_t>(-1));
      log.print(level, formatMessageLine(level, msg.source, finish), true);
      log.popScope(success, true);
    } else {
      finish += TextFormatter::format("<mut2> ({} us)</>", msg.elapsedUs);
      log.print(level, formatMessageLine(level, msg.source, finish), false);
    }
    return;
  }
  }
}

std::string timestampForLogLine() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t nowTime = std::chrono::system_clock::to_time_t(now);

  std::tm localTime{};

#if defined(_WIN32)
  localtime_s(&localTime, &nowTime);
#else
  localtime_r(&nowTime, &localTime);
#endif

  std::ostringstream out;
  out << std::put_time(&localTime, "%H:%M:%S");
  return out.str();
}

constexpr uint8_t kFinalBit = 0x08;
constexpr uint8_t kPinnedBit = 0x10;

constexpr uint8_t packLine(Level level, size_t depth,
                           bool isScopeFinal) noexcept {
  const uint8_t packedDepth = static_cast<uint8_t>(depth < 7 ? depth : 7);
  return static_cast<uint8_t>((static_cast<uint8_t>(level) & 0x07) |
                              (isScopeFinal ? kFinalBit : 0) |
                              (packedDepth << 5));
}

constexpr Level unpackLevel(uint8_t packed) noexcept {
  return static_cast<Level>(packed & 0x07);
}

constexpr bool unpackFinal(uint8_t packed) noexcept {
  return (packed & kFinalBit) != 0;
}

constexpr bool unpackPinned(uint8_t packed) noexcept {
  return (packed & kPinnedBit) != 0;
}

constexpr size_t unpackDepth(uint8_t packed) noexcept { return packed >> 5; }

} // namespace

LogSystem::SinkId LogSystem::addSink(Sink sink) {
  std::lock_guard lock(mutex_);
  const SinkId id = nextSinkId_++;
  sinks_.emplace(id, std::move(sink));
  return id;
}

void LogSystem::removeSink(SinkId id) {
  std::lock_guard lock(mutex_);
  sinks_.erase(id);
}

LogSystem::ConsoleWriterId LogSystem::setConsoleWriter(ConsoleWriter writer) {
  std::lock_guard lock(mutex_);
  const ConsoleWriterId id = nextConsoleWriterId_++;
  consoleWriter_ = std::move(writer);
  consoleWriterId_ = id;
  return id;
}

void LogSystem::resetConsoleWriter(ConsoleWriterId id) {
  std::lock_guard lock(mutex_);
  if (consoleWriterId_ != id)
    return;

  consoleWriter_ = {};
  consoleWriterId_ = 0;
}

void LogSystem::writeConsole(std::string_view text) {
  ConsoleWriter writer;
  {
    std::lock_guard lock(mutex_);
    writer = consoleWriter_;
  }

  std::lock_guard consoleLock(consoleMutex_);
  if (writer)
    writer(text);
  else
    std::cout << text << std::flush;
}

void LogSystem::write(Level level, const TextFormatter &text) {
  std::vector<Sink> sinks;

  {
    std::lock_guard lock(mutex_);

    if (file_.is_open()) {
      const auto &style = LogStyle::get(level);
      file_ << timestampForLogLine() << ' '
            << std::format("[{}] {}", style.label, text.plain()) << '\n';
    }

    sinks.reserve(sinks_.size());
    for (const auto &[id, sink] : sinks_)
      sinks.push_back(sink);
  }

  const LogEvent event{.level = level, .text = text};

  for (auto &sink : sinks)
    sink(event);
}

void LoggerImpl::print(Level level, const TextFormatter &text,
                       bool isScopeFinal) {
  LogSystem::write(level, text);

  if (scopeCount_ != 0) {
    const auto &scope = scopes_[scopeCount_ - 1];

    if (level == Level::Warning ||
        (LogModes::isError(level) &&
         !hasMode(scope.mode, LogMode::SuppressError))) {
      for (uint8_t i = 0; i < scopeCount_; ++i)
        scopes_[i].hadProblem = true;
    }

    if (!isScopeFinal && level != Level::Action &&
        !LogModes::shouldKeep({.mode = scope.mode,
                               .level = level,
                               .success = true,
                               .depth = scopeCount_,
                               .maxDepth = scope.maxDepth,
                               .hadProblem = scope.hadProblem})) {
      return;
    }

    lines_.push_back(packLine(level, scopeCount_, isScopeFinal));
  }

  LogSystem::writeConsole(std::string(indent_, ' ') + text.render() + '\n');
}

void LoggerImpl::printBlank() {
  if (scopeCount_ != 0)
    lines_.push_back(packLine(Level::Blank, scopeCount_, false));

  LogSystem::writeConsole("\n");
}

void LoggerImpl::pushScope(LogMode mode, size_t maxDepth) {
  auto &scope = scopes_[scopeCount_];
  scope.start = static_cast<uint32_t>(lines_.size());
  scope.mode = mode;
  scope.maxDepth = maxDepth;
  scope.hadProblem = false;
  ++scopeCount_;
}

void LoggerImpl::popScope(bool success, bool hasFinal) {
  const auto &scope = scopes_[scopeCount_ - 1];
  const size_t begin = scope.start;
  const size_t end = lines_.size();
  const size_t count = end - begin;

  std::string output;
  if (count != 0 && scopeCount_ > 1)
    output += std::format("\033[{}A", count);

  const bool verbose = hasMode(scope.mode, LogMode::Verbose);

  auto shouldKeepLine = [&](size_t index, bool actionKept) {
    const uint8_t packed = lines_[index];
    const Level level = unpackLevel(packed);
    const bool isCurrentFinal =
        hasFinal && (index + 1 == end) && unpackFinal(packed);

    if (unpackPinned(packed) &&
        (verbose || unpackDepth(packed) < scope.maxDepth))
      return true;

    if (level == Level::Blank)
      return LogModes::shouldKeepGap(scope.mode, actionKept);

    return LogModes::shouldKeep({.mode = scope.mode,
                                 .level = level,
                                 .success = success,
                                 .depth = unpackDepth(packed),
                                 .maxDepth = scope.maxDepth,
                                 .isCurrentFinal = isCurrentFinal,
                                 .isScopeFinal = unpackFinal(packed),
                                 .hadProblem = scope.hadProblem});
  };

  bool keptAction = false;
  for (size_t i = begin; i < end; ++i) {
    if (unpackLevel(lines_[i]) == Level::Action && shouldKeepLine(i, false)) {
      keptAction = true;
      break;
    }
  }

  size_t write = begin;

  for (size_t i = begin; i < end; ++i) {
    const uint8_t packed = lines_[i];
    const bool keep = shouldKeepLine(i, keptAction);

    if (keep) {
      if (scopeCount_ > 1)
        output += "\r\033[1B";
      lines_[write++] = static_cast<uint8_t>(packed | kPinnedBit);
    } else {
      if (scopeCount_ > 1)
        output += "\r\033[M";
    }
  }

  if (!output.empty())
    LogSystem::writeConsole(output);

  --scopeCount_;

  if (scopeCount_ == 0) {
    lines_.clear();
    lines_.shrink_to_fit();
  } else {
    lines_.resize(write);
  }
}

void LogSystem::setPath(const std::filesystem::path &path) {
  std::lock_guard lock(mutex_);
  path_ = path;

  if (file_.is_open())
    file_.close();

  std::filesystem::create_directories(path.parent_path());

  file_.open(path, std::ios::out | std::ios::trunc);
}

std::filesystem::path LogSystem::path_;
std::ofstream LogSystem::file_;
std::mutex LogSystem::mutex_;
std::mutex LogSystem::consoleMutex_;
std::mutex LogSystem::messagesMutex_;
std::unordered_map<LogSystem::SinkId, LogSystem::Sink> LogSystem::sinks_;
LogSystem::SinkId LogSystem::nextSinkId_ = 1;
LogSystem::ConsoleWriter LogSystem::consoleWriter_;
LogSystem::ConsoleWriterId LogSystem::consoleWriterId_ = 0;
LogSystem::ConsoleWriterId LogSystem::nextConsoleWriterId_ = 1;
Lattice::Message::SinkId LogSystem::messagesSinkId_ = 0;

void LogSystem::attachMessages(Lattice::MessageFilter filter) {
  std::lock_guard lock(messagesMutex_);
  if (messagesSinkId_ != 0) {
    Lattice::Message::setFilter(messagesSinkId_, filter);
    return;
  }
  messagesSinkId_ = Lattice::Message::subscribe(handleMessage, filter);
}

void LogSystem::setMessagesFilter(Lattice::MessageFilter filter) {
  std::lock_guard lock(messagesMutex_);
  if (messagesSinkId_ != 0)
    Lattice::Message::setFilter(messagesSinkId_, filter);
}

void LogSystem::detachMessages() {
  std::lock_guard lock(messagesMutex_);
  if (messagesSinkId_ == 0)
    return;
  const auto id = std::exchange(messagesSinkId_, 0);
  Lattice::Message::unsubscribe(id);
}

bool LogSystem::isMessagesAttached() noexcept {
  std::lock_guard lock(messagesMutex_);
  return messagesSinkId_ != 0;
}

void LogSystem::forwardToMessages(Level level, std::string_view tag,
                                  std::string_view plainText) {
  const auto mapped = mapLogLevel(level);
  if (!mapped ||
      !Lattice::Message::hasSubscribers(*mapped, Lattice::MessageKind::Event))
    return;
  auto &match = forwardingMatch();
  if (match.active && match.level == *mapped && match.source == tag &&
      match.text == plainText)
    return;

  struct Guard {
    ForwardingMatch &slot;
    ForwardingMatch previous;
    ~Guard() { slot = previous; }
  } guard{match, match};

  match = {true, *mapped, tag, plainText};
  Lattice::Message::emit(*mapped, tag, plainText);
}

// Local to the function: a DLL cannot export thread_local data.
LoggerImpl &LogSystem::current() {
  thread_local LoggerImpl logger;
  return logger;
}
const std::filesystem::path &LogSystem::getPath() { return path_; }
