#pragma once

#include <chrono>
#include <cstdint>
#include <exception>
#include <format>
#include <functional>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

#include <lattice-messages/Visibility.hpp>
#include <lattice-tools/Exception.hpp>

namespace Lattice {

namespace detail {
LT_MESSAGES uint64_t reserveMessageId() noexcept;
} // namespace detail

enum class MessageLevel : uint8_t {
  Trace,
  Info,
  Ok,
  Action,
  Warning,
  Error,
  Exception,
};

constexpr std::string_view messageLevelName(MessageLevel level) noexcept {
  switch (level) {
  case MessageLevel::Trace:
    return "trace";
  case MessageLevel::Info:
    return "info";
  case MessageLevel::Ok:
    return "ok";
  case MessageLevel::Action:
    return "action";
  case MessageLevel::Warning:
    return "warning";
  case MessageLevel::Error:
    return "error";
  case MessageLevel::Exception:
    return "exception";
  }
  return "info";
}

enum class MessageLevelMask : uint8_t {
  None = 0,
  Trace = 1u << static_cast<uint8_t>(MessageLevel::Trace),
  Info = 1u << static_cast<uint8_t>(MessageLevel::Info),
  Ok = 1u << static_cast<uint8_t>(MessageLevel::Ok),
  Action = 1u << static_cast<uint8_t>(MessageLevel::Action),
  Warning = 1u << static_cast<uint8_t>(MessageLevel::Warning),
  Error = 1u << static_cast<uint8_t>(MessageLevel::Error),
  Exception = 1u << static_cast<uint8_t>(MessageLevel::Exception),
  Problems = static_cast<uint8_t>(Warning) | static_cast<uint8_t>(Error) |
      static_cast<uint8_t>(Exception),
  All = static_cast<uint8_t>(Trace) | static_cast<uint8_t>(Info) |
      static_cast<uint8_t>(Ok) | static_cast<uint8_t>(Action) |
      static_cast<uint8_t>(Warning) | static_cast<uint8_t>(Error) |
      static_cast<uint8_t>(Exception),
};

constexpr MessageLevelMask messageLevelBit(MessageLevel level) noexcept {
  const auto shift = static_cast<uint8_t>(level);
  return shift < 7 ? static_cast<MessageLevelMask>(1u << shift)
                   : MessageLevelMask::None;
}

constexpr MessageLevelMask operator|(MessageLevelMask lhs,
                                     MessageLevelMask rhs) noexcept {
  return static_cast<MessageLevelMask>(static_cast<uint8_t>(lhs) |
                                       static_cast<uint8_t>(rhs));
}

constexpr MessageLevelMask operator&(MessageLevelMask lhs,
                                     MessageLevelMask rhs) noexcept {
  return static_cast<MessageLevelMask>(static_cast<uint8_t>(lhs) &
                                       static_cast<uint8_t>(rhs));
}

constexpr MessageLevelMask operator~(MessageLevelMask value) noexcept {
  return static_cast<MessageLevelMask>(~static_cast<uint8_t>(value)) &
         MessageLevelMask::All;
}

constexpr MessageLevelMask &operator|=(MessageLevelMask &lhs,
                                       MessageLevelMask rhs) noexcept {
  lhs = lhs | rhs;
  return lhs;
}

constexpr MessageLevelMask &operator&=(MessageLevelMask &lhs,
                                       MessageLevelMask rhs) noexcept {
  lhs = lhs & rhs;
  return lhs;
}

constexpr MessageLevelMask operator|(MessageLevel lhs,
                                     MessageLevel rhs) noexcept {
  return messageLevelBit(lhs) | messageLevelBit(rhs);
}

constexpr MessageLevelMask operator|(MessageLevel lhs,
                                     MessageLevelMask rhs) noexcept {
  return messageLevelBit(lhs) | rhs;
}

constexpr MessageLevelMask operator|(MessageLevelMask lhs,
                                     MessageLevel rhs) noexcept {
  return lhs | messageLevelBit(rhs);
}

enum class MessageKind : uint8_t {
  Event,
  ScopeBegin,
  ScopeEnd,
};

enum class MessageKindMask : uint8_t {
  None = 0,
  Event = 1u << static_cast<uint8_t>(MessageKind::Event),
  ScopeBegin = 1u << static_cast<uint8_t>(MessageKind::ScopeBegin),
  ScopeEnd = 1u << static_cast<uint8_t>(MessageKind::ScopeEnd),
  Scopes = static_cast<uint8_t>(ScopeBegin) | static_cast<uint8_t>(ScopeEnd),
  All = static_cast<uint8_t>(Event) | static_cast<uint8_t>(ScopeBegin) |
      static_cast<uint8_t>(ScopeEnd),
};

constexpr MessageKindMask messageKindBit(MessageKind kind) noexcept {
  const auto shift = static_cast<uint8_t>(kind);
  return shift < 3 ? static_cast<MessageKindMask>(1u << shift)
                   : MessageKindMask::None;
}

constexpr MessageKindMask operator|(MessageKindMask lhs,
                                    MessageKindMask rhs) noexcept {
  return static_cast<MessageKindMask>(static_cast<uint8_t>(lhs) |
                                      static_cast<uint8_t>(rhs));
}

constexpr MessageKindMask operator&(MessageKindMask lhs,
                                    MessageKindMask rhs) noexcept {
  return static_cast<MessageKindMask>(static_cast<uint8_t>(lhs) &
                                      static_cast<uint8_t>(rhs));
}

constexpr MessageKindMask operator~(MessageKindMask value) noexcept {
  return static_cast<MessageKindMask>(~static_cast<uint8_t>(value)) &
         MessageKindMask::All;
}

constexpr MessageKindMask &operator|=(MessageKindMask &lhs,
                                      MessageKindMask rhs) noexcept {
  lhs = lhs | rhs;
  return lhs;
}

constexpr MessageKindMask &operator&=(MessageKindMask &lhs,
                                      MessageKindMask rhs) noexcept {
  lhs = lhs & rhs;
  return lhs;
}

constexpr MessageKindMask operator|(MessageKind lhs, MessageKind rhs) noexcept {
  return messageKindBit(lhs) | messageKindBit(rhs);
}

constexpr MessageKindMask operator|(MessageKind lhs,
                                    MessageKindMask rhs) noexcept {
  return messageKindBit(lhs) | rhs;
}

constexpr MessageKindMask operator|(MessageKindMask lhs,
                                    MessageKind rhs) noexcept {
  return lhs | messageKindBit(rhs);
}

struct MessageFilter {
  MessageLevelMask levels = MessageLevelMask::All;
  MessageKindMask kinds = MessageKindMask::All;

  constexpr bool matches(MessageLevel level,
                         MessageKind kind = MessageKind::Event) const noexcept {
    return (levels & messageLevelBit(level)) != MessageLevelMask::None &&
           (kinds & messageKindBit(kind)) != MessageKindMask::None;
  }

  static constexpr MessageFilter all() noexcept { return {}; }

  static constexpr MessageFilter none() noexcept {
    return {.levels = MessageLevelMask::None, .kinds = MessageKindMask::None};
  }

  static constexpr MessageFilter
  events(MessageLevelMask levelMask = MessageLevelMask::All) noexcept {
    return {.levels = levelMask, .kinds = MessageKindMask::Event};
  }

  static constexpr MessageFilter problems() noexcept {
    return {.levels = MessageLevelMask::Problems,
            .kinds = MessageKindMask::All};
  }
};

/**
 * Structured message payload and process-wide thread-safe bus for
 * notifications, diagnostics, and operation scopes.
 *
 * View fields (`source`, `text`, `code`) are valid for the duration of
 * subscriber callbacks; consumers retaining messages across calls should copy
 * the strings they need.
 */
struct LT_MESSAGES Message {
  using SinkId = uint64_t;
  using Sink = std::function<void(const Message &)>;

  uint64_t id = 0;
  std::chrono::system_clock::time_point time{};
  MessageLevel level = MessageLevel::Info;
  MessageKind kind = MessageKind::Event;
  std::string_view source;
  std::string_view text;
  std::string_view code;
  std::source_location location{};
  uint64_t scopeId = 0;
  uint64_t parentScopeId = 0;
  uint64_t elapsedUs = 0;
  bool hasLocation = false;

  static SinkId subscribe(Sink sink,
                          MessageFilter filter = MessageFilter::all());
  static void setFilter(SinkId id, MessageFilter filter);
  static void unsubscribe(SinkId id);
  static bool hasSubscribers() noexcept;
  static bool hasSubscribers(MessageLevel level,
                             MessageKind kind = MessageKind::Event) noexcept;
  static uint64_t currentScope() noexcept;

  static uint64_t emit(Message message);
  static uint64_t emit(MessageLevel level, std::string_view source,
                       std::string_view text);

  template <typename... Args>
    requires(sizeof...(Args) > 0)
  static uint64_t emit(MessageLevel level, std::string_view source,
                       std::format_string<Args...> format, Args &&...args) {
    if (!hasSubscribers(level, MessageKind::Event))
      return detail::reserveMessageId();
    const std::string formatted =
        std::format(format, std::forward<Args>(args)...);
    return emit(level, source, std::string_view{formatted});
  }

  static uint64_t trace(std::string_view source, std::string_view text) {
    return emit(MessageLevel::Trace, source, text);
  }
  template <typename... Args>
    requires(sizeof...(Args) > 0)
  static uint64_t trace(std::string_view source,
                        std::format_string<Args...> format, Args &&...args) {
    return emit(MessageLevel::Trace, source, format,
                std::forward<Args>(args)...);
  }

  static uint64_t info(std::string_view source, std::string_view text) {
    return emit(MessageLevel::Info, source, text);
  }
  template <typename... Args>
    requires(sizeof...(Args) > 0)
  static uint64_t info(std::string_view source,
                       std::format_string<Args...> format, Args &&...args) {
    return emit(MessageLevel::Info, source, format,
                std::forward<Args>(args)...);
  }

  static uint64_t ok(std::string_view source, std::string_view text) {
    return emit(MessageLevel::Ok, source, text);
  }
  template <typename... Args>
    requires(sizeof...(Args) > 0)
  static uint64_t ok(std::string_view source,
                     std::format_string<Args...> format, Args &&...args) {
    return emit(MessageLevel::Ok, source, format, std::forward<Args>(args)...);
  }

  static uint64_t action(std::string_view source, std::string_view text) {
    return emit(MessageLevel::Action, source, text);
  }
  template <typename... Args>
    requires(sizeof...(Args) > 0)
  static uint64_t action(std::string_view source,
                         std::format_string<Args...> format, Args &&...args) {
    return emit(MessageLevel::Action, source, format,
                std::forward<Args>(args)...);
  }

  static uint64_t warning(std::string_view source, std::string_view text) {
    return emit(MessageLevel::Warning, source, text);
  }
  template <typename... Args>
    requires(sizeof...(Args) > 0)
  static uint64_t warning(std::string_view source,
                          std::format_string<Args...> format, Args &&...args) {
    return emit(MessageLevel::Warning, source, format,
                std::forward<Args>(args)...);
  }

  static uint64_t error(std::string_view source, std::string_view text) {
    return emit(MessageLevel::Error, source, text);
  }
  template <typename... Args>
    requires(sizeof...(Args) > 0)
  static uint64_t error(std::string_view source,
                        std::format_string<Args...> format, Args &&...args) {
    return emit(MessageLevel::Error, source, format,
                std::forward<Args>(args)...);
  }

  static uint64_t exception(const ExceptionBase &error,
                            std::string_view code = {});
  static uint64_t exception(std::string_view fallbackSource,
                            const std::exception &error,
                            std::string_view code = {});
  static uint64_t exception(std::string_view source, std::string_view text) {
    return emit(MessageLevel::Exception, source, text);
  }
  template <typename... Args>
    requires(sizeof...(Args) > 0)
  static uint64_t exception(std::string_view source,
                            std::format_string<Args...> format,
                            Args &&...args) {
    return emit(MessageLevel::Exception, source, format,
                std::forward<Args>(args)...);
  }
};

/**
 * Move-only RAII guard owning one Message::subscribe token.
 */
class LT_MESSAGES MessageSubscription {
public:
  MessageSubscription() = default;
  explicit MessageSubscription(Message::Sink sink,
                               MessageFilter filter = MessageFilter::all());
  MessageSubscription(const MessageSubscription &) = delete;
  MessageSubscription &operator=(const MessageSubscription &) = delete;
  MessageSubscription(MessageSubscription &&other) noexcept;
  MessageSubscription &operator=(MessageSubscription &&other) noexcept;
  ~MessageSubscription();

  void setFilter(MessageFilter filter);
  void reset();
  Message::SinkId id() const noexcept { return id_; }
  explicit operator bool() const noexcept { return id_ != 0; }

private:
  Message::SinkId id_ = 0;
};

/**
 * Move-only RAII scope emitting ScopeBegin/ScopeEnd around an operation on the
 * current thread.
 */
class LT_MESSAGES MessageScope {
public:
  MessageScope(std::string_view source, std::string_view text);

  template <typename... Args>
    requires(sizeof...(Args) > 0)
  MessageScope(std::string_view source, std::format_string<Args...> format,
               Args &&...args)
      : MessageScope(source, Message::hasSubscribers(MessageLevel::Action,
                                                     MessageKind::ScopeBegin)
                                 ? std::string{std::format(
                                       format, std::forward<Args>(args)...)}
                                 : std::string{}) {}

  MessageScope(const MessageScope &) = delete;
  MessageScope &operator=(const MessageScope &) = delete;
  MessageScope(MessageScope &&other) noexcept;
  MessageScope &operator=(MessageScope &&other) noexcept;
  ~MessageScope();

  void finish(std::string_view text = "Done");

  template <typename... Args>
    requires(sizeof...(Args) > 0)
  void finish(std::format_string<Args...> format, Args &&...args) {
    if (!active_)
      return;
    const std::string formatted =
        Message::hasSubscribers(MessageLevel::Ok, MessageKind::ScopeEnd)
            ? std::format(format, std::forward<Args>(args)...)
            : std::string{};
    finish(std::string_view{formatted});
  }

  void fail(std::string_view text);
  void fail(const ExceptionBase &error, std::string_view code = {});

  template <typename... Args>
    requires(sizeof...(Args) > 0)
  void fail(std::format_string<Args...> format, Args &&...args) {
    if (!active_)
      return;
    const std::string formatted =
        Message::hasSubscribers(MessageLevel::Exception, MessageKind::ScopeEnd)
            ? std::format(format, std::forward<Args>(args)...)
            : std::string{};
    fail(std::string_view{formatted});
  }

  void cancel() noexcept;
  uint64_t id() const noexcept { return scopeId_; }
  explicit operator bool() const noexcept { return active_; }

private:
  using Clock = std::chrono::steady_clock;

  void close(MessageLevel level, std::string_view text, std::string_view code,
             std::source_location location, bool hasLocation);

  std::string source_;
  uint64_t scopeId_ = 0;
  uint64_t parentScopeId_ = 0;
  Clock::time_point startTime_{};
  bool active_ = false;
};

} // namespace Lattice
