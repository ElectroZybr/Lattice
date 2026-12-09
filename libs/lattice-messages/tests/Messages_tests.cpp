#include <lattice-messages/Messages.hpp>
#include <lattice-test/Tests.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace Lattice;

namespace {

struct RecordedMessage {
  uint64_t id = 0;
  std::chrono::system_clock::time_point time{};
  MessageLevel level = MessageLevel::Info;
  MessageKind kind = MessageKind::Event;
  std::string source;
  std::string text;
  std::string code;
  std::source_location location{};
  uint64_t scopeId = 0;
  uint64_t parentScopeId = 0;
  uint64_t elapsedUs = 0;
  bool hasLocation = false;
};

RecordedMessage copyMessage(const Message &msg) {
  return {
      .id = msg.id,
      .time = msg.time,
      .level = msg.level,
      .kind = msg.kind,
      .source = std::string(msg.source),
      .text = std::string(msg.text),
      .code = std::string(msg.code),
      .location = msg.location,
      .scopeId = msg.scopeId,
      .parentScopeId = msg.parentScopeId,
      .elapsedUs = msg.elapsedUs,
      .hasLocation = msg.hasLocation,
  };
}

struct SampleOwner {};

struct CountingArg {
  int *calls = nullptr;
};

} // namespace

template <> struct std::formatter<CountingArg> : std::formatter<int> {
  auto format(const CountingArg &arg, std::format_context &ctx) const {
    if (arg.calls)
      ++(*arg.calls);
    return std::formatter<int>::format(7, ctx);
  }
};

TEST(Messages_EmitSubscribeAndRaii, Lattice::Fixture,
     "Структурные поля, монотонный id, RAII-подписка и пропуск форматирования "
     "без подписчиков.") {
  REQUIRE(!Message::hasSubscribers());

  int formatCalls = 0;
  const uint64_t unsubscribedId =
      Message::info("Idle", "value={}", CountingArg{&formatCalls});
  REQUIRE(unsubscribedId > 0);
  REQUIRE(formatCalls == 0);

  std::vector<RecordedMessage> log;
  MessageSubscription sub(
      [&](const Message &msg) { log.push_back(copyMessage(msg)); });
  REQUIRE(sub);
  REQUIRE(sub.id() != 0);
  REQUIRE(Message::hasSubscribers());

  MessageSubscription movedSub = std::move(sub);
  REQUIRE(!sub);
  REQUIRE(movedSub);

  const uint64_t id1 = Message::emit(Message{
      .level = MessageLevel::Warning,
      .source = "Disk",
      .text = "Low space",
      .code = "DISK_LOW",
  });
  const uint64_t id2 =
      Message::info("Disk", "free={}GB", CountingArg{&formatCalls});

  REQUIRE(formatCalls == 1);
  REQUIRE(id1 > unsubscribedId);
  REQUIRE(id2 > id1);
  REQUIRE(log.size() == 2);

  CHECK(log[0].id == id1);
  CHECK(log[0].time != std::chrono::system_clock::time_point{});
  CHECK(log[0].level == MessageLevel::Warning);
  CHECK(log[0].kind == MessageKind::Event);
  CHECK(log[0].source == "Disk");
  CHECK(log[0].text == "Low space");
  CHECK(log[0].code == "DISK_LOW");
  CHECK(log[0].scopeId == 0);
  CHECK(!log[0].hasLocation);

  CHECK(log[1].id == id2);
  CHECK(log[1].level == MessageLevel::Info);
  CHECK(log[1].source == "Disk");
  CHECK(log[1].text == "free=7GB");

  movedSub.reset();
  REQUIRE(!movedSub);
  REQUIRE(!Message::hasSubscribers());
}

TEST(Messages_FormatHelpersAndException, Lattice::Fixture,
     "Сокращения уровней, messageLevelName и Message::exception из "
     "Lattice::ExceptionBase и std::exception.") {
  CHECK(messageLevelName(MessageLevel::Trace) == "trace");
  CHECK(messageLevelName(MessageLevel::Info) == "info");
  CHECK(messageLevelName(MessageLevel::Ok) == "ok");
  CHECK(messageLevelName(MessageLevel::Action) == "action");
  CHECK(messageLevelName(MessageLevel::Warning) == "warning");
  CHECK(messageLevelName(MessageLevel::Error) == "error");
  CHECK(messageLevelName(MessageLevel::Exception) == "exception");

  std::vector<RecordedMessage> log;
  MessageSubscription sub(
      [&](const Message &msg) { log.push_back(copyMessage(msg)); });

  Message::trace("T", "t{}", 1);
  Message::info("I", "i{}", 2);
  Message::ok("O", "o{}", 3);
  Message::action("A", "a{}", 4);
  Message::warning("W", "w{}", 5);
  Message::error("E", "e{}", 6);
  Message::exception("X", "x{}", 7);

  const Exception<SampleOwner> err("bad {}", 42);
  Message::exception(err, "E_SAMPLE");
  const std::exception &asBase = err;
  Message::exception("Fallback", asBase, "E_POLY");
  const std::runtime_error plain("plain runtime");
  Message::exception("Fallback", plain, "E_STD");

  REQUIRE(log.size() == 10);
  CHECK(log[0].level == MessageLevel::Trace);
  CHECK(log[1].level == MessageLevel::Info);
  CHECK(log[2].level == MessageLevel::Ok);
  CHECK(log[3].level == MessageLevel::Action);
  CHECK(log[4].level == MessageLevel::Warning);
  CHECK(log[5].level == MessageLevel::Error);
  CHECK(log[6].level == MessageLevel::Exception);

  const auto &exc = log[7];
  CHECK(exc.level == MessageLevel::Exception);
  CHECK(exc.source == err.tag());
  CHECK(exc.text == "bad 42");
  CHECK(exc.code == "E_SAMPLE");
  CHECK(exc.hasLocation);
  CHECK(exc.location.line() > 0);

  const auto &poly = log[8];
  CHECK(poly.level == MessageLevel::Exception);
  CHECK(poly.source == err.tag());
  CHECK(poly.text == "bad 42");
  CHECK(poly.code == "E_POLY");
  CHECK(poly.hasLocation);
  CHECK(poly.location.line() == err.source().line());

  const auto &stdExc = log[9];
  CHECK(stdExc.level == MessageLevel::Exception);
  CHECK(stdExc.source == "Fallback");
  CHECK(stdExc.text == "plain runtime");
  CHECK(stdExc.code == "E_STD");
  CHECK(!stdExc.hasLocation);
}

TEST(Messages_NestedScopesFailCancelAndOutOfOrder, Lattice::Fixture,
     "Вложенные MessageScope, finish, fail(ExceptionBase), cancel, move и "
     "не-LIFO закрытие.") {
  std::vector<RecordedMessage> log;
  MessageSubscription sub(
      [&](const Message &msg) { log.push_back(copyMessage(msg)); });

  {
    MessageScope outer("PackageManager", "Loading {}", 2);
    const uint64_t outerId = outer.id();
    REQUIRE(outer);
    REQUIRE(outerId != 0);
    REQUIRE(Message::currentScope() == outerId);

    {
      MessageScope inner("PackageManager", "Checking");
      const uint64_t innerId = inner.id();
      REQUIRE(innerId != outerId);
      REQUIRE(Message::currentScope() == innerId);
      Message::info("PackageManager", "deps ok");
      inner.finish("Ready");
      REQUIRE(!inner);
      REQUIRE(Message::currentScope() == outerId);
    }

    // Cancelled scope removes itself from stack without ScopeEnd
    {
      MessageScope cancelled("PackageManager", "Cancelled");
      REQUIRE(Message::currentScope() == cancelled.id());
      cancelled.cancel();
      REQUIRE(!cancelled);
      REQUIRE(Message::currentScope() == outerId);
    }

    // Destructor without finish emits ScopeEnd with "aborted" and Exception
    // level
    {
      MessageScope movedTarget("PackageManager", "Temp");
      MessageScope moved(std::move(movedTarget));
      REQUIRE(!movedTarget);
      REQUIRE(moved);
    }

    // Out-of-order finish on outer while inner2 is still active leaves stack
    // consistent
    {
      MessageScope inner2("PackageManager", "Step2");
      const uint64_t inner2Id = inner2.id();
      outer.finish("OuterDone");
      REQUIRE(Message::currentScope() == inner2Id);
      const Exception<SampleOwner> err("step2 boom");
      inner2.fail(err, "E_STEP2");
    }
    REQUIRE(Message::currentScope() == 0);
  }

  // Sequence: outer Begin, inner Begin, info, inner End, cancelled Begin, moved
  // Begin, moved End(aborted),
  //           inner2 Begin, outer End(OuterDone), inner2 End(Exception)
  REQUIRE(log.size() == 10);
  CHECK(log[0].kind == MessageKind::ScopeBegin);
  CHECK(log[0].parentScopeId == 0);
  CHECK(log[1].kind == MessageKind::ScopeBegin);
  CHECK(log[1].parentScopeId == log[0].scopeId);
  CHECK(log[2].kind == MessageKind::Event);
  CHECK(log[2].scopeId == log[1].scopeId);
  CHECK(log[3].kind == MessageKind::ScopeEnd);
  CHECK(log[3].level == MessageLevel::Ok);
  CHECK(log[3].scopeId == log[1].scopeId);
  CHECK(log[3].text == "Ready");

  CHECK(log[4].kind == MessageKind::ScopeBegin);
  CHECK(log[4].text == "Cancelled");
  CHECK(log[5].kind == MessageKind::ScopeBegin);
  CHECK(log[6].kind == MessageKind::ScopeEnd);
  CHECK(log[6].level == MessageLevel::Exception);
  CHECK(log[6].text == "aborted");

  CHECK(log[8].kind == MessageKind::ScopeEnd);
  CHECK(log[8].scopeId == log[0].scopeId);
  CHECK(log[8].text == "OuterDone");

  CHECK(log[9].kind == MessageKind::ScopeEnd);
  CHECK(log[9].level == MessageLevel::Exception);
  CHECK(log[9].text == "step2 boom");
  CHECK(log[9].code == "E_STEP2");
  CHECK(log[9].hasLocation);
}

TEST(Messages_ReentrantSinkNoDeadlock, Lattice::Fixture,
     "Подписчик может вызывать subscribe, unsubscribe и emit внутри колбека "
     "без deadlock.") {
  std::vector<std::string> seen;
  Message::SinkId selfId = 0;
  Message::SinkId dynamicId = 0;

  selfId = Message::subscribe([&](const Message &msg) {
    seen.emplace_back(msg.text);
    if (msg.text == "trigger") {
      Message::unsubscribe(selfId);
      dynamicId = Message::subscribe([&](const Message &inner) {
        seen.push_back("dyn:" + std::string(inner.text));
      });
      Message::info("Test", "nested");
    }
  });

  Message::info("Test", "trigger");
  Message::info("Test", "after");
  Message::unsubscribe(dynamicId);

  REQUIRE(seen.size() == 3);
  CHECK(seen[0] == "trigger");
  CHECK(seen[1] == "dyn:nested");
  CHECK(seen[2] == "dyn:after");
}

TEST(Messages_MultithreadedEmitAndScopes, Lattice::Fixture,
     "Многопоточный emit и изолированные thread-local MessageScope дают "
     "уникальные id без гонок.") {
  std::mutex mutex;
  std::vector<RecordedMessage> log;
  MessageSubscription sub([&](const Message &msg) {
    std::lock_guard lock(mutex);
    log.push_back(copyMessage(msg));
  });

  constexpr int kThreads = 4;
  constexpr int kPerThread = 25;
  std::vector<std::thread> workers;
  workers.reserve(kThreads);
  for (int t = 0; t < kThreads; ++t) {
    workers.emplace_back([t] {
      MessageScope scope("Worker", "t{}", t);
      const uint64_t sid = scope.id();
      for (int i = 0; i < kPerThread; ++i) {
        if (Message::currentScope() != sid)
          return;
        Message::info("Worker", "m{}:{}", t, i);
      }
      scope.finish("ok");
    });
  }
  for (auto &w : workers)
    w.join();

  REQUIRE(log.size() == static_cast<size_t>(kThreads * (kPerThread + 2)));
  std::set<uint64_t> ids;
  for (const auto &entry : log) {
    ids.insert(entry.id);
    if (entry.kind == MessageKind::ScopeBegin)
      CHECK(entry.parentScopeId == 0);
  }
  CHECK(ids.size() == log.size());
}

TEST(Messages_BitmaskFilterAndFormatSkip, Lattice::Fixture,
     "Подписки получают только совпадающие (level, kind), а невостребованное "
     "форматирование пропускается даже при наличии других подписчиков.") {
  std::vector<RecordedMessage> problemsLog;
  MessageSubscription problemsSub(
      [&](const Message &msg) { problemsLog.push_back(copyMessage(msg)); },
      MessageFilter::events(MessageLevelMask::Problems));

  std::vector<RecordedMessage> customLog;
  MessageSubscription customSub(
      [&](const Message &msg) { customLog.push_back(copyMessage(msg)); },
      MessageFilter{.levels = MessageLevel::Warning | MessageLevel::Error,
                    .kinds = MessageKindMask::Event});

  REQUIRE(Message::hasSubscribers());
  REQUIRE(Message::hasSubscribers(MessageLevel::Warning));
  REQUIRE(Message::hasSubscribers(MessageLevel::Exception));
  REQUIRE(!Message::hasSubscribers(MessageLevel::Trace));
  REQUIRE(!Message::hasSubscribers(MessageLevel::Info));
  REQUIRE(
      !Message::hasSubscribers(MessageLevel::Action, MessageKind::ScopeBegin));

  int skippedFormats = 0;
  int scopeBeginFormats = 0;
  int scopeEndFormats = 0;
  int problemFormats = 0;

  Message::trace("Idle", "v={}", CountingArg{&skippedFormats});
  Message::info("Idle", "v={}", CountingArg{&skippedFormats});
  Message::ok("Idle", "v={}", CountingArg{&skippedFormats});

  uint64_t activeScopeId = 0;
  {
    MessageScope scope("Job", "start {}", CountingArg{&scopeBeginFormats});
    activeScopeId = scope.id();
    REQUIRE(Message::currentScope() == activeScopeId);
    Message::warning("Job", "warn {}", CountingArg{&problemFormats});
    scope.finish("end {}", CountingArg{&scopeEndFormats});
  }
  REQUIRE(Message::currentScope() == 0);

  Message::error("Job", "err {}", CountingArg{&problemFormats});
  Message::exception("Job", "fatal {}", CountingArg{&problemFormats});

  REQUIRE(skippedFormats == 0);
  REQUIRE(scopeBeginFormats == 0);
  REQUIRE(scopeEndFormats == 0);
  REQUIRE(problemFormats == 3);

  REQUIRE(problemsLog.size() == 3);
  CHECK(problemsLog[0].level == MessageLevel::Warning);
  CHECK(problemsLog[0].scopeId == activeScopeId);
  CHECK(problemsLog[1].level == MessageLevel::Error);
  CHECK(problemsLog[2].level == MessageLevel::Exception);

  REQUIRE(customLog.size() == 2);
  CHECK(customLog[0].level == MessageLevel::Warning);
  CHECK(customLog[1].level == MessageLevel::Error);
}

TEST(Messages_DynamicFilterUpdateAndReentrantSetFilter, Lattice::Fixture,
     "setFilter динамически обновляет активную маску и безопасен из "
     "колбека.") {
  std::vector<RecordedMessage> captured;
  MessageSubscription sub;
  sub = MessageSubscription(
      [&](const Message &msg) {
        captured.push_back(copyMessage(msg));
        if (msg.text == "switch-none")
          sub.setFilter(MessageFilter::none());
      },
      MessageFilter::problems());

  Message::info("Dyn", "ignored-1");
  Message::warning("Dyn", "kept-warn");
  REQUIRE(captured.size() == 1);

  sub.setFilter(MessageFilter::all());
  REQUIRE(Message::hasSubscribers(MessageLevel::Info));
  Message::info("Dyn", "kept-info");
  Message::info("Dyn", "switch-none");
  Message::error("Dyn", "ignored-after-none");
  REQUIRE(!Message::hasSubscribers(MessageLevel::Error));
  REQUIRE(captured.size() == 3);

  sub.setFilter(MessageFilter::events(MessageLevelMask::Ok));
  REQUIRE(Message::hasSubscribers(MessageLevel::Ok));
  REQUIRE(!Message::hasSubscribers(MessageLevel::Ok, MessageKind::ScopeEnd));
  {
    MessageScope scope("Dyn", "scope-ignored");
    scope.finish("end-ignored");
  }
  Message::ok("Dyn", "kept-ok");

  REQUIRE(captured.size() == 4);
  CHECK(captured[0].text == "kept-warn");
  CHECK(captured[1].text == "kept-info");
  CHECK(captured[2].text == "switch-none");
  CHECK(captured[3].text == "kept-ok");
}
