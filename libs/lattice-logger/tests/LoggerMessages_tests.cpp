#include <algorithm>
#include <string>
#include <thread>
#include <vector>

#include <lattice-logger/Logger.hpp>
#include <lattice-messages/Messages.hpp>
#include <lattice-test/Tests.hpp>

struct LoggerMessagesFixture : Lattice::Fixture {
  std::vector<LogEvent> events;
  LogSystem::SinkId sinkId = 0;
  LogSystem::ConsoleWriterId writerId = 0;
  std::string console;
  LogMode previousMode = LogModes::Default;

  LoggerMessagesFixture() {
    previousMode = LogSystem::current().defaultMode();
    Logger::setDefaultMode(LogMode::Verbose | LogMode::Gap);
    writerId = LogSystem::setConsoleWriter(
        [this](std::string_view text) { console.append(text); });
    sinkId = LogSystem::addSink(
        [this](const LogEvent &event) { events.push_back(event); });
  }

  ~LoggerMessagesFixture() {
    LogSystem::removeSink(sinkId);
    LogSystem::resetConsoleWriter(writerId);
    Logger::setDefaultMode(previousMode);
    LogSystem::detachMessages();
  }
};

TEST(LoggerMessages_AttachRoutesEventsAndDetachStops, LoggerMessagesFixture,
     "Messages should flow to LogSystem when attached and stop after "
     "detaching.") {
  Lattice::Message::info("Early", "ignored");
  REQUIRE(fixture.events.empty());

  {
    LogMessagesAttachment attachment;
    REQUIRE(LogSystem::isMessagesAttached());

    Lattice::Message::trace("Kernel", "trace detail");
    Lattice::Message::info("Kernel", "info detail");
    Lattice::Message::ok("Kernel", "ok detail");
    Lattice::Message::warning("Kernel", "warn detail");
    Lattice::Message::error("Kernel", "error detail");
    Lattice::Message::exception("Kernel", "exception detail");
  }

  REQUIRE(!LogSystem::isMessagesAttached());
  Lattice::Message::error("Late", "ignored");

  REQUIRE(fixture.events.size() == 6);
  REQUIRE(fixture.events[0].level == Level::Info);
  REQUIRE(fixture.events[1].level == Level::Info);
  REQUIRE(fixture.events[2].level == Level::Ok);
  REQUIRE(fixture.events[3].level == Level::Warning);
  REQUIRE(fixture.events[4].level == Level::Error);
  REQUIRE(fixture.events[5].level == Level::Exception);
  REQUIRE(fixture.events[0].text.plain().find("[Kernel] trace detail") !=
          std::string::npos);
  REQUIRE(fixture.events[3].text.plain().find("[Kernel] warn detail") !=
          std::string::npos);
  REQUIRE(fixture.events[5].text.plain().find("[Kernel] exception detail") !=
          std::string::npos);
}

TEST(LoggerMessages_AngleBracketsAreLiteralAndProduceNoDiagnostics,
     LoggerMessagesFixture,
     "Angle brackets in structured Messages source or text must be printed "
     "verbatim without TextFormatter diagnostics.") {
  LogMessagesAttachment attachment;

  Lattice::Message::error("<Runtime>", "Expected <path>=<value>, got <bad>");

  REQUIRE(fixture.events.size() == 1);
  REQUIRE(fixture.events[0].level == Level::Error);
  REQUIRE(fixture.events[0].text.plain().find(
              "[<Runtime>] Expected <path>=<value>, got <bad>") !=
          std::string::npos);
}

TEST(LoggerMessages_MessageScopeDrivesLoggerScopesAndMidScopeAttachIsSafe,
     LoggerMessagesFixture,
     "MessageScope should open and close LoggerImpl scopes with problem "
     "annotation, and attaching mid-scope should not underflow.") {
  std::thread worker([] {
    Logger::setDefaultMode(LogMode::Clean);
    LogMessagesAttachment attachment;
    {
      Lattice::MessageScope scope("Loader", "Loading 'Pkg'");
      Lattice::Message::warning("Loader", "minor issue");
      scope.finish("Loaded 'Pkg'");
    }
    {
      Lattice::MessageScope scope("Loader", "Failing 'Bad'");
      scope.fail("aborted load");
    }
  });
  worker.join();

  REQUIRE(fixture.events.size() == 5);
  REQUIRE(fixture.events[0].level == Level::Action);
  REQUIRE(fixture.events[1].level == Level::Warning);
  REQUIRE(fixture.events[2].level == Level::Ok);
  REQUIRE(fixture.events[2].text.plain().find("Loaded 'Pkg'") !=
          std::string::npos);
  REQUIRE(fixture.events[2].text.plain().find("(warn)") != std::string::npos);
  REQUIRE(fixture.events[3].level == Level::Action);
  REQUIRE(fixture.events[4].level == Level::Exception);
  REQUIRE(fixture.events[4].text.plain().find("aborted load") !=
          std::string::npos);

  fixture.events.clear();
  {
    Lattice::MessageScope orphan("Mid", "started before attach");
    LogMessagesAttachment attachment;
    orphan.finish("done");
  }
  REQUIRE(fixture.events.size() == 1);
  REQUIRE(fixture.events[0].level == Level::Ok);
  REQUIRE(fixture.events[0].text.plain().find("[Mid] done") !=
          std::string::npos);
}

TEST(LoggerMessages_LegacyLoggerForwardsOnceToMessagesWithoutDuplication,
     LoggerMessagesFixture,
     "Legacy Logger calls should reach both LogSystem sinks and external "
     "Messages subscribers exactly once.") {
  LogMessagesAttachment attachment;

  struct Captured {
    Lattice::MessageLevel level;
    std::string source;
    std::string text;
  };
  std::vector<Captured> busMessages;
  Lattice::MessageSubscription sub([&](const Lattice::Message &msg) {
    busMessages.push_back(
        {msg.level, std::string(msg.source), std::string(msg.text)});
    if (msg.source == "Caller")
      Lattice::Message::info("Sibling", "nested from subscriber");
  });

  Logger::warning("Caller", "<wrn>careful</> value");

  REQUIRE(fixture.events.size() == 2);
  REQUIRE(fixture.events[0].level == Level::Warning);
  REQUIRE(fixture.events[0].text.plain().find("[Caller] careful value") !=
          std::string::npos);
  REQUIRE(fixture.events[0].text.markup().find("#ffff55") != std::string::npos);
  REQUIRE(fixture.events[1].level == Level::Info);
  REQUIRE(fixture.events[1].text.plain().find(
              "[Sibling] nested from subscriber") != std::string::npos);

  REQUIRE(busMessages.size() == 2);
  REQUIRE(busMessages[0].level == Lattice::MessageLevel::Warning);
  REQUIRE(busMessages[0].source == "Caller");
  REQUIRE(busMessages[0].text == "careful value");
  REQUIRE(busMessages[1].level == Lattice::MessageLevel::Info);
  REQUIRE(busMessages[1].source == "Sibling");
  REQUIRE(busMessages[1].text == "nested from subscriber");
}

TEST(TextFormatter_LoggerReportsDiagnostics, LoggerMessagesFixture,
     "Logger should turn formatter diagnostics into ordinary warning events.") {
  const TextFormatter text("<h>unclosed");

  Logger::message(text);

  REQUIRE(fixture.events.size() == 2);
  REQUIRE(fixture.events[0].level == Level::Warning);
  REQUIRE(fixture.events[0].text.plain().find("TextFormatter at 1:1") !=
          std::string::npos);
  REQUIRE(fixture.events[0].text.plain().find("<h>unclosed") !=
          std::string::npos);
  REQUIRE(fixture.events[1].level == Level::Message);
}
