#include <cmath>
#include <functional>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

#include <Lattice/Lattice.hpp>

namespace Lattice::ParamRulesTests {

struct Settings {
  float dt = 0.01f;
  int64_t steps = 10;
  std::string mode = "shaded";
  std::string label;
  std::string shape = "sphere(1)";
  std::thread::id applied;

  ParamResult setShape(const std::string &text) {
    applied = std::this_thread::get_id();
    if (const auto at = text.find('?'); at != std::string::npos)
      return reject(ParamError::Invalid, "unexpected '?'", at, at + 1,
                    {"sphere", "box"});
    shape = text;
    return {};
  }
};

/// Commands of an owner: posted work waits for the owner's next turn (any
/// call).
struct DeferringQueue {
  std::vector<std::function<void()>> pending;
  int calls = 0;
  int posts = 0;

  void post(std::function<void()> work) {
    ++posts;
    pending.push_back(std::move(work));
  }

  template <class F> void call(F &&work) {
    ++calls;
    runPending();
    work();
  }

  void runPending() {
    auto ready = std::move(pending);
    pending.clear();
    for (auto &work : ready)
      work();
  }
};

/// Runs every call on a thread of its own.
struct ThreadQueue {
  template <class F> void call(F &&work) {
    std::thread([&] { work(); }).join();
  }
};

/// Records what its field held when it was destroyed.
struct Tracked {
  float value = 0.0f;
  float *last = nullptr;
  explicit Tracked(float *last) : last(last) {}
  ~Tracked() { *last = value; }
};

struct Counted {
  int changes = 0;
  uint64_t token = 0;
  Exports *exports = nullptr;

  explicit Counted(Exports &exports) : exports(&exports) {
    token = exports.observeParameters([this](ExportId, ParamChange change) {
      if (change == ParamChange::Set)
        ++changes;
    });
  }
  ~Counted() { exports->unobserveParameters(token); }
};

TEST(ParamRules_RangeIncludesEnds, RuntimeFixture,
     "range: концы входят, вне диапазона и NaN — отказ Range без записи и "
     "уведомления.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  const ExportId dt = settings.param("dt", &Settings::dt).range(1e-6f, 0.1f);
  Counted observed{exports};

  REQUIRE(exports.set(dt, 0.1));
  REQUIRE(exports.set(dt, 1e-6));
  REQUIRE(observed.changes == 2);

  for (double bad :
       {0.5, -1.0, std::nan(""), std::numeric_limits<double>::infinity()}) {
    const auto result = exports.set(dt, bad);
    REQUIRE(!result);
    REQUIRE(result.rejection().code == ParamError::Range);
  }
  REQUIRE(settings->dt == 1e-6f);
  REQUIRE(observed.changes == 2);

  const auto rules = exports.rules(dt);
  REQUIRE(rules.min && rules.max && *rules.min == 1e-6 && *rules.max == 0.1);
  REQUIRE(!rules.setter && rules.choices.empty());
}

TEST(ParamRules_OverrideRange, RuntimeFixture,
     "Range and value are written together and restored on reset") {
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  const ExportId id = settings.param("steps", &Settings::steps).range(1, 20);
  auto &exports = fixture.run_ctx.nodes.exports;
  ExportsView view{fixture.run_ctx.nodes};
  const ParamRange range{Value{30}, Value{40}};
  CHECK(!view.setRange(id, range));
  CHECK(!view.rangeOverride(id));
  REQUIRE(view.setRange(id, range, Value{35}));
  CHECK(settings->steps == 35);
  CHECK(view.rules(id).min == 30.0);
  CHECK(!exports.set(id, 20));
  CHECK(!view.resetRange(id));
  CHECK(view.rules(id).max == 40.0);
  REQUIRE(view.resetRange(id, Value{15}));
  CHECK(settings->steps == 15);
  CHECK(!view.rangeOverride(id));
  CHECK(view.rules(id).min == 1.0);
}

TEST(ParamRules_RangeAndLink, RuntimeFixture,
     "A new range and link are validated together") {
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  auto source = fixture.build(fixture.root).emplace<Settings>("source");
  const auto id = settings.param("steps", &Settings::steps).range(1, 20).id();
  const auto target =
      static_cast<ExportId>(source.param("steps", &Settings::steps));
  auto &exports = fixture.run_ctx.nodes.exports;
  ExportsView view{fixture.run_ctx.nodes};
  REQUIRE(exports.set(target, 31));
  REQUIRE(view.setRange(id, {Value{30}, Value{40}}, Value{"&/source/steps"}));
  CHECK(settings->steps == 31);
  CHECK(view.link(id)->target == target);
  CHECK(!view.setRange(id, {Value{2}, Value{9}}, Value{"&/source/steps"}));
  CHECK(view.rules(id).min == 30.0);
  REQUIRE(exports.set(target, 36));
  CHECK(settings->steps == 36);
}

TEST(ParamRules_FloatReadsAsWritten, RuntimeFixture,
     "float показывается кратчайшей записью: 0.01f — это 0.01, и обратная "
     "запись даёт то же число.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  const ExportId dt = settings.param("dt", &Settings::dt);
  REQUIRE(exports.value(dt).toString() == "0.01");
  REQUIRE(formatNumber(0.1) == "0.1" &&
          formatNumber(1.0 / 3.0) == "0.3333333333333333");
  REQUIRE(Value{std::stod(exports.value(dt).toString())}.get<float>() == 0.01f);
  REQUIRE(exports.set(dt, exports.value(dt)));
  REQUIRE(settings->dt == 0.01f);
}

TEST(ParamRules_ChoicesAndLength, RuntimeFixture,
     "choices: отказ Choice со списком допустимого; maxLength: отказ Length с "
     "участком.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  const ExportId mode =
      settings.param("mode", &Settings::mode).choices({"shaded", "wireframe"});
  const ExportId label = settings.param("label", &Settings::label).maxLength(4);

  REQUIRE(exports.set(mode, std::string{"wireframe"}));
  const auto refused = exports.set(mode, std::string{"Shaded"});
  REQUIRE(!refused && refused.rejection().code == ParamError::Choice);
  REQUIRE(refused.rejection().expected.size() == 2);
  REQUIRE(settings->mode == "wireframe");
  REQUIRE(exports.rules(mode).choices.size() == 2);

  REQUIRE(exports.set(label, std::string{"abcd"}));
  const auto tooLong = exports.set(label, std::string{"abcdef"});
  REQUIRE(!tooLong && tooLong.rejection().code == ParamError::Length);
  REQUIRE(tooLong.rejection().begin == 4 && tooLong.rejection().end == 6);
  REQUIRE(settings->label == "abcd");
  REQUIRE(exports.rules(label).maxLength == 4u);
}

TEST(ParamRules_TypeMismatchIsARejection, RuntimeFixture,
     "Значение другого типа — отказ Type, а не исключение; поле не меняется.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  const ExportId plain = settings.param("steps", &Settings::steps);
  const ExportId ranged = settings.param("dt", &Settings::dt).range(0.0f, 1.0f);

  for (ExportId id : {plain, ranged}) {
    const auto result = exports.set(id, std::string{"fast"});
    REQUIRE(!result && result.rejection().code == ParamError::Type);
  }
  REQUIRE(settings->steps == 10 && settings->dt == 0.01f);
}

TEST(ParamRules_RawSetterChecksToo, RuntimeFixture,
     "Сырой resolved.set проверяет правила так же: обойти их нечем.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  const ExportId dt = settings.param("dt", &Settings::dt).range(0.0f, 1.0f);
  const auto resolved = exports.resolve(dt);

  REQUIRE(!resolved.set(resolved.object, Value{2.0}));
  REQUIRE(resolved.set(resolved.object, Value{0.5}));
  REQUIRE(settings->dt == 0.5f);
}

TEST(ParamRules_OwnSetter, RuntimeFixture,
     "Свой сеттер — метод или лямбда: применяет или отказывает с участком; "
     "правила — до него.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  const ExportId shape =
      settings.param("shape", &Settings::shape, &Settings::setShape)
          .maxLength(16);
  int lambdaCalls = 0;
  const ExportId steps = settings.param(
      "steps", &Settings::steps,
      [&](Settings &target, const int64_t &value) -> ParamResult {
        ++lambdaCalls;
        if (value % 2)
          return reject(ParamError::Invalid, "steps must be even");
        target.steps = value;
        return {};
      });
  Counted observed{exports};

  REQUIRE(exports.set(shape, std::string{"box(2)"}));
  REQUIRE(settings->shape == "box(2)");

  const auto refused = exports.set(shape, std::string{"box(?)"});
  REQUIRE(!refused && refused.rejection().code == ParamError::Invalid);
  REQUIRE(refused.rejection().begin == 4 && refused.rejection().end == 5);
  REQUIRE(refused.rejection().expected.size() == 2);
  REQUIRE(settings->shape == "box(2)");

  const auto tooLong = exports.set(shape, std::string(20, 'x'));
  REQUIRE(!tooLong && tooLong.rejection().code == ParamError::Length);
  REQUIRE(settings->shape == "box(2)");

  REQUIRE(!exports.set(steps, int64_t(3)));
  REQUIRE(exports.set(steps, int64_t(4)));
  REQUIRE(settings->steps == 4 && lambdaCalls == 2);
  REQUIRE(observed.changes == 2);
  REQUIRE(exports.rules(shape).setter && exports.rules(shape).maxLength == 16u);
}

TEST(ParamRules_OwnerThread, RuntimeFixture,
     "executeOn: простая запись уходит без ожидания и видна следующему чтению; "
     "сеттер — в "
     "потоке владельца с ответом; отказ по правилам не заходит в очередь.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto root = fixture.build(fixture.root);
  auto queue = root.emplace<DeferringQueue>("queue");
  auto settings = root.emplace<Settings>("settings");
  settings.executeOn(queue);
  const ExportId dt = settings.param("dt", &Settings::dt).range(0.0f, 1.0f);
  const ExportId shape =
      settings.param("shape", &Settings::shape, &Settings::setShape);

  REQUIRE(exports.set(dt, 0.5));
  REQUIRE(queue->posts == 1 && queue->calls == 0);
  REQUIRE(settings->dt == 0.01f);
  REQUIRE(exports.value<double>(dt) == 0.5);
  REQUIRE(queue->calls == 1 && queue->pending.empty());

  REQUIRE(!exports.set(dt, 2.0));
  REQUIRE(queue->posts == 1 && queue->calls == 1);

  REQUIRE(!exports.set(shape, std::string{"?"}));
  REQUIRE(queue->calls == 2);
  REQUIRE(exports.set(shape, std::string{"box(1)"}));
  REQUIRE(queue->calls == 3 && settings->shape == "box(1)");
}

TEST(ParamRules_SetterRunsOnOwnerThread, RuntimeFixture,
     "Свой сеттер выполняется в потоке, который обслуживает очередь "
     "владельца.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto root = fixture.build(fixture.root);
  auto queue = root.emplace<ThreadQueue>("queue");
  auto settings = root.emplace<Settings>("settings");
  settings.executeOn(queue);
  const ExportId shape =
      settings.param("shape", &Settings::shape, &Settings::setShape);

  REQUIRE(exports.set(shape, std::string{"box(1)"}));
  REQUIRE(settings->applied != std::thread::id{});
  REQUIRE(settings->applied != std::this_thread::get_id());
}

TEST(ParamRules_PostedWriteLandsBeforeDestruction, RuntimeFixture,
     "Отложенная запись доходит до объекта до его уничтожения.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto root = fixture.build(fixture.root);
  auto queue = root.emplace<DeferringQueue>("queue");
  float last = -1.0f;
  auto branch = root.branch("branch");
  auto tracked = branch.emplace<Tracked>("tracked", &last);
  tracked.executeOn(queue);
  const ExportId value = tracked.param("value", &Tracked::value);

  REQUIRE(exports.set(value, 0.75));
  REQUIRE(queue->pending.size() == 1);
  fixture.run_ctx.nodes.ops.destroyBranch(branch.id());
  REQUIRE(last == 0.75f);
  REQUIRE(queue->pending.empty());
}

TEST(ParamRules_EmptyRangeIsRefused, RuntimeFixture,
     "Пустой диапазон и пустой список выбора — ошибка объявления.") {
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  bool emptyRange = false;
  try {
    settings.param("dt", &Settings::dt).range(1.0f, 0.0f);
  } catch (const ExceptionBase &) {
    emptyRange = true;
  }
  REQUIRE(emptyRange);
  bool noChoices = false;
  try {
    settings.param("mode", &Settings::mode).choices({});
  } catch (const ExceptionBase &) {
    noChoices = true;
  }
  REQUIRE(noChoices);
}

TEST(ParamRules_LockedSoftGuard, RuntimeFixture,
     "locked: мягкий флаг на любом экспорте, виден в rules, меняется setLocked "
     "с уведомлением и не блокирует set.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  const ExportId dt = settings.param("dt", &Settings::dt).locked();
  const ExportId steps = settings.param("steps", &Settings::steps);

  std::vector<std::pair<ExportId, ParamChange>> events;
  const auto token =
      exports.observeParameters([&](ExportId id, ParamChange change) {
        events.emplace_back(id, change);
      });

  REQUIRE(exports.locked(dt));
  REQUIRE(exports.rules(dt).locked);
  REQUIRE(!exports.locked(steps));
  REQUIRE(!exports.rules(steps).locked);

  // Soft guard: Exports::set still works.
  REQUIRE(exports.set(dt, 0.25));
  REQUIRE(settings->dt == 0.25f);

  // Toggle lock via ExportsView notifies ParamChange::Lock.
  ExportsView view{fixture.run_ctx.nodes};
  REQUIRE(view.setLocked(dt, false));
  REQUIRE(!view.locked(dt));
  REQUIRE(!view.rules(dt).locked);
  REQUIRE(view.setLocked(steps, true));
  REQUIRE(view.locked(steps));
  REQUIRE(events.size() == 3);
  REQUIRE(events[1].first == dt && events[1].second == ParamChange::Lock);
  REQUIRE(events[2].first == steps && events[2].second == ParamChange::Lock);

  exports.unobserveParameters(token);
}

TEST(ParamRules_UnitId, RuntimeFixture,
     "unit: интернирование строковой метки единицы (0 по умолчанию) и ручной "
     "uint16_t видны в rules и ExportsView.") {
  auto settings = fixture.build(fixture.root).emplace<Settings>("settings");
  auto other = fixture.build(fixture.root).emplace<Settings>("other");
  const ExportId dt = settings.param("dt", &Settings::dt).unit("ms");
  const ExportId period = other.param("period", &Settings::dt).unit("ms");
  const ExportId rate = settings.param("rate", &Settings::steps).unit("fps");
  const ExportId empty = other.param("empty", &Settings::steps).unit("");
  const ExportId raw =
      settings.param("raw", &Settings::mode).unit(uint16_t{42});
  const ExportId steps = settings.param("steps", &Settings::label);

  ExportsView view{fixture.run_ctx.nodes};
  REQUIRE(view.unit(dt) != 0u);
  REQUIRE(view.unit(dt) == view.unit(period));
  REQUIRE(view.unit(rate) != 0u);
  REQUIRE(view.unit(rate) != view.unit(dt));
  REQUIRE(view.unitSymbol(dt) == "ms");
  REQUIRE(view.unitSymbol(view.unit(rate)) == "fps");
  REQUIRE(view.rules(dt).unit == view.unit(dt));
  REQUIRE(view.unit(empty) == 0u);
  REQUIRE(view.unit(raw) == 42u);
  REQUIRE(view.unit(steps) == 0u);
  REQUIRE(view.rules(steps).unit == 0u);
}

} // namespace Lattice::ParamRulesTests
