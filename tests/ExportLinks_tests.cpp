#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

#include <Lattice/Lattice.hpp>
#include <Lattice/kernel/PipelineAPI.hpp>
#include <cmath>
#include <limits>
#include <thread>

namespace Lattice {

namespace {

struct Palette {
  std::string bg = "#1b1b1f";
  std::string scene = "#000000";
  std::string panel = "#111111";
  double size = 1.0;
};

struct Calls {
  int reloads = 0;
  int rebuilds = 0;
  void reload() { ++reloads; }
  void rebuild() { ++rebuilds; }
  void resize(double) {}
};

} // namespace

TEST(ExportLinks_FollowAndOwnValue, RuntimeFixture,
     "Параметр-ссылка берёт значение цели и её записи; своё значение снимает "
     "ссылку, `&имя` ставит снова.") {
  Palette palette;
  auto root = fixture.build(fixture.root);
  const ExportId bg = root.param("bg", palette.bg);
  const ExportId scene = root.param("scene", palette.scene);
  auto &exports = fixture.run_ctx.nodes.exports;
  ExportsView view{fixture.run_ctx.nodes};

  std::vector<std::pair<ExportId, ParamChange>> changes;
  const auto token =
      exports.observeParameters([&](ExportId id, ParamChange change) {
        changes.emplace_back(id, change);
      });

  REQUIRE(view.set(exports.resolve(scene), Value{"&bg"}));
  REQUIRE(palette.scene == "#1b1b1f");
  REQUIRE(view.link(scene) && view.link(scene)->target == bg &&
          view.link(scene)->name == "bg");
  REQUIRE((changes.back() == std::pair{scene, ParamChange::Link}));

  REQUIRE(exports.set(bg, Value{"#2e3440"}));
  REQUIRE(palette.scene == "#2e3440");
  REQUIRE((changes.back() == std::pair{scene, ParamChange::Follow}));

  REQUIRE(exports.set(scene, Value{"#3b4252"}));
  REQUIRE(!view.link(scene));
  REQUIRE(exports.set(bg, Value{"#000001"}));
  REQUIRE(palette.scene == "#3b4252");
  REQUIRE(!exports.get(bg)->linked);

  REQUIRE(view.set(exports.resolve(scene), Value{"\\&literal"}));
  REQUIRE(palette.scene == "&literal");
  exports.unobserveParameters(token);
}

TEST(ExportLinks_ChainAndLoop, RuntimeFixture,
     "Цепочка ссылок проталкивает значение по порядку; ссылка, замыкающая "
     "круг, — отказ.") {
  Palette palette;
  auto root = fixture.build(fixture.root);
  const ExportId bg = root.param("bg", palette.bg);
  const ExportId scene = root.param("scene", palette.scene);
  const ExportId panel = root.param("panel", palette.panel);
  auto &exports = fixture.run_ctx.nodes.exports;

  REQUIRE(exports.link(scene, bg));
  REQUIRE(exports.link(panel, scene));
  REQUIRE(palette.panel == "#1b1b1f");
  REQUIRE(exports.set(bg, Value{"#abcdef"}));
  REQUIRE(palette.scene == "#abcdef" && palette.panel == "#abcdef");

  const auto loop = exports.link(bg, panel);
  REQUIRE(!loop && loop.rejection().code == ParamError::Link);
  REQUIRE(!exports.link(bg, bg));
}

TEST(ExportLinks_RefusedKindTypeAndName, RuntimeFixture,
     "Ссылка на экспорт другого типа, другого вида или неизвестное имя — "
     "отказ, значение не меняется.") {
  Palette palette;
  Calls calls;
  auto root = fixture.build(fixture.root);
  const ExportId bg = root.param("bg", palette.bg);
  const ExportId size = root.param("size", palette.size);
  const ExportId reload = root.action("reload", [&] { calls.reload(); });
  const ExportId resize =
      root.action<double>("resize", [&](double x) { calls.resize(x); }, {"x"});
  auto &exports = fixture.run_ctx.nodes.exports;
  ExportsView view{fixture.run_ctx.nodes};

  REQUIRE(!exports.link(size, bg));
  REQUIRE(palette.size == 1.0);
  REQUIRE(!exports.link(bg, reload));
  REQUIRE(!exports.link(reload, resize));
  const auto unknown = view.link(bg, "nothing");
  REQUIRE(!unknown && unknown.rejection().code == ParamError::Link);
}

TEST(ExportLinks_ActionForwards, RuntimeFixture,
     "Действие-ссылка переадресует вызов цели; снятие ссылки возвращает своё "
     "действие.") {
  Calls calls;
  auto root = fixture.build(fixture.root);
  auto graphics = root.branch("Graphics");
  auto main = graphics.branch("main");
  const ExportId rebuild = main.action("rebuild", [&] { calls.rebuild(); });
  const ExportId reload = root.action("reload", [&] { calls.reload(); });
  auto &exports = fixture.run_ctx.nodes.exports;
  ExportsView view{fixture.run_ctx.nodes};

  REQUIRE(view.link(reload, "/Graphics/main/rebuild"));
  exports.invoke(reload);
  REQUIRE(calls.rebuilds == 1 && calls.reloads == 0);
  const ResolvedExport resolved = exports.resolve(reload);
  ActionContext context;
  resolved.invoke(resolved.object, context, {});
  REQUIRE(calls.rebuilds == 2);

  exports.unlink(reload);
  exports.invoke(reload);
  REQUIRE(calls.rebuilds == 2 && calls.reloads == 1);
  REQUIRE(!exports.get(rebuild)->linked);
}

TEST(ExportLinks_BrokenKeepsValue, RuntimeFixture,
     "Цель ушла с веткой: ссылка остаётся оборванной, значение — последним; "
     "своя запись её снимает.") {
  Palette source;
  Palette palette;
  auto root = fixture.build(fixture.root);
  auto theme = root.branch("Theme");
  theme.param("bg", source.bg);
  const ExportId scene = root.param("scene", palette.scene);
  auto &exports = fixture.run_ctx.nodes.exports;
  ExportsView view{fixture.run_ctx.nodes};

  REQUIRE(view.link(scene, "/Theme/bg"));
  REQUIRE(palette.scene == "#1b1b1f");
  exports.remove(theme.id());
  REQUIRE(view.link(scene) && view.link(scene)->target == InvalidExportId &&
          view.link(scene)->name == "/Theme/bg");
  REQUIRE(palette.scene == "#1b1b1f");
  REQUIRE(exports.set(scene, Value{"#222222"}));
  REQUIRE(!view.link(scene));
}

TEST(ExportLinks_FollowsByDeclaration, RuntimeFixture,
     "follows в композиции ставит ссылку по умолчанию без события для "
     "наблюдателей.") {
  Palette palette;
  auto root = fixture.build(fixture.root);
  const ExportId bg = root.param("bg", palette.bg);
  auto &exports = fixture.run_ctx.nodes.exports;
  int heard = 0;
  const auto token =
      exports.observeParameters([&](ExportId, ParamChange) { ++heard; });

  const ExportId scene = root.param("scene", palette.scene).follows("bg");
  REQUIRE(heard == 0 && palette.scene == "#1b1b1f");
  REQUIRE(exports.link(scene)->target == bg);
  exports.unobserveParameters(token);
}

TEST(ExportLinks_AmbiguousName, RuntimeFixture,
     "Имя, которое Context видит у двух узлов, — отказ со списком путей "
     "кандидатов.") {
  Palette first;
  Palette second;
  Palette palette;
  auto root = fixture.build(fixture.root);
  auto light = root.branch("light");
  auto dark = root.branch("dark");
  light.globalParam("bg", first.bg);
  dark.globalParam("bg", second.bg);
  const ExportId scene = root.param("scene", palette.scene);
  ExportsView view{fixture.run_ctx.nodes};

  const auto refused = view.link(scene, "bg");
  REQUIRE(!refused && refused.rejection().code == ParamError::Link);
  REQUIRE((refused.rejection().expected ==
           std::vector<std::string>{"/light/bg", "/dark/bg"}));
}

} // namespace Lattice

namespace Lattice {

namespace {
void composeLook(NodeBuild root) {
  auto palette = root.emplace<Palette>("palette");
  palette.param("bg", palette->bg);
}
} // namespace

TEST(ExportLinks_PathAsTreeShowsIt, RuntimeFixture,
     "Путь ссылки принимает сегменты, как их показывает дерево: тип "
     "безымянного корня пакета и `Тип:имя`.") {
  auto &nodes = fixture.run_ctx.nodes;
  const auto type =
      fixture.run_ctx.blueprints.addComposition("Look", composeLook);
  const auto look = nodes.builder.add(fixture.root, type);
  REQUIRE(nodes.registry.require(look).name.empty());
  Palette palette;
  const ExportId scene =
      fixture.build(fixture.root).param("scene", palette.scene);
  ExportsView view{nodes};

  REQUIRE(view.link(scene, "/Look/palette/bg"));
  REQUIRE(palette.scene == "#1b1b1f");
  REQUIRE(view.link(scene, "/Look/Palette:palette/bg"));
  REQUIRE(!view.link(scene, "/Other/palette/bg"));
  nodes.ops.destroyBranch(look);
}

TEST(ExportLinks_NumericCoercion, RuntimeFixture,
     "Ссылки между числовыми типами (int64 <-> double с llround, bool -> "
     "число) работают с проверкой правил.") {
  int64_t step = 7;
  double ratio = 0.0;
  int64_t count = 0;
  int64_t bounded = 1;
  bool flag = true;
  std::string text = "hi";
  auto root = fixture.build(fixture.root);
  const ExportId stepId = root.param("step", step);
  const ExportId ratioId = root.param("ratio", ratio);
  const ExportId countId = root.param("count", count);
  const ExportId boundedId =
      root.param("bounded", bounded).range(int64_t{0}, int64_t{10});
  const ExportId flagId = root.param("flag", flag);
  const ExportId textId = root.param("text", text);
  auto &exports = fixture.run_ctx.nodes.exports;

  REQUIRE(exports.link(ratioId, stepId));
  REQUIRE(ratio == 7.0);
  REQUIRE(exports.set(stepId, Value{int64_t{12}}));
  REQUIRE(ratio == 12.0);

  REQUIRE(exports.link(countId, ratioId));
  REQUIRE(exports.set(ratioId, Value{3.6}));
  REQUIRE(count == 4);
  REQUIRE(exports.set(ratioId, Value{-2.6}));
  REQUIRE(count == -3);

  REQUIRE(!exports.link(boundedId, ratioId));
  REQUIRE(exports.set(ratioId, Value{4.2}));
  REQUIRE(exports.link(boundedId, ratioId));
  REQUIRE(bounded == 4);
  // Out-of-range after rounding keeps last value
  REQUIRE(exports.set(ratioId, Value{25.4}));
  REQUIRE(bounded == 4);
  // NaN cannot link into int64
  ratio = std::numeric_limits<double>::quiet_NaN();
  REQUIRE(!exports.link(countId, ratioId));
  ratio = 2.0;

  REQUIRE(exports.link(countId, flagId));
  REQUIRE(count == 1);
  REQUIRE(exports.link(ratioId, flagId));
  REQUIRE(ratio == 1.0);
  REQUIRE(exports.set(flagId, Value{false}));
  REQUIRE(ratio == 0.0);

  // Reverse bool or string coercion must be refused
  REQUIRE(!exports.link(flagId, countId));
  REQUIRE(!exports.link(textId, countId));
  REQUIRE(!exports.link(ratioId, textId));
}

TEST(ExportLinks_VectorComponent, RuntimeFixture,
     "Скаляр может следовать за компонентой вектора (.x/.y/.z/.w) и "
     "обновляться по записи и по цепочке.") {
  glm::vec2 v2{1.5f, 2.5f};
  glm::vec3 v3{3.0f, 4.0f, 5.2f};
  double sx = 0.0;
  double sy = 0.0;
  int64_t iz = 0;
  double localX = 0.0;

  auto root = fixture.build(fixture.root);
  const ExportId v2Id = root.param("v2", v2);
  const ExportId v3Id = root.param("v3", v3);
  const ExportId sxId = root.param("sx", sx);
  const ExportId syId = root.param("sy", sy);
  const ExportId izId = root.param("iz", iz);
  root.param("pos", v3);
  const ExportId localXId = root.param("localX", localX).follows("pos.x");
  REQUIRE(localX == 3.0);
  auto &exports = fixture.run_ctx.nodes.exports;
  ExportsView view{fixture.run_ctx.nodes};

  REQUIRE(exports.link(localXId, v3Id, "v3.x", 0));
  REQUIRE(view.link(sxId, "/v3.x"));
  REQUIRE(sx == 3.0);
  REQUIRE(view.link(sxId)->component == 0);
  REQUIRE(view.link(syId, "/v2.y"));
  REQUIRE(sy == 2.5);
  REQUIRE(view.link(izId, "/v3.z"));
  REQUIRE(iz == 5);
  REQUIRE(!view.link(syId, "/v2.z"));

  // Propagate updates through component and chain
  double chained = 0.0;
  const ExportId chainedId = root.param("chained", chained);
  REQUIRE(exports.link(chainedId, izId));
  REQUIRE(exports.set(v3Id, Value{glm::vec3{7.0f, 8.0f, 9.7f}}));
  REQUIRE(sx == 7.0);
  REQUIRE(iz == 10);
  REQUIRE(chained == 10.0);

  // Ambiguous vector component candidates keep suffix
  auto a = root.branch("a");
  auto b = root.branch("b");
  glm::vec3 pa{1.0f, 0.0f, 0.0f};
  glm::vec3 pb{2.0f, 0.0f, 0.0f};
  a.globalParam("sharedPos", pa);
  b.globalParam("sharedPos", pb);
  const auto amb = view.link(sxId, "sharedPos.y");
  REQUIRE(!amb && amb.rejection().code == ParamError::Link);
  REQUIRE((amb.rejection().expected ==
           std::vector<std::string>{"/a/sharedPos.y", "/b/sharedPos.y"}));
  (void)v2Id;
}

TEST(ExportLinks_MarkChangedAndFlush, RuntimeFixture,
     "markChanged с фонового потока и flushChanged в maintain доставляют "
     "Follow наблюдателям и ссылкам.") {
  std::atomic<int64_t> counter{0};
  double follower = -1.0;
  auto root = fixture.build(fixture.root);
  auto &exports = fixture.run_ctx.nodes.exports;
  const ExportId counterId = exports.accessor<int64_t>(
      root.id(), "counter",
      [&] { return counter.load(std::memory_order_acquire); },
      [](const int64_t &) -> ParamResult { return {}; });
  const ExportId followerId = root.param("follower", follower);
  REQUIRE(exports.link(followerId, counterId));
  REQUIRE(follower == 0.0);

  int counterFollows = 0;
  int setEvents = 0;
  const auto token =
      exports.observeParameters([&](ExportId id, ParamChange change) {
        if (change == ParamChange::Set)
          ++setEvents;
        if (id == counterId && change == ParamChange::Follow)
          ++counterFollows;
      });

  std::thread worker([&] {
    for (int i = 1; i <= 5; ++i) {
      counter.store(i, std::memory_order_release);
      exports.markChanged(counterId);
    }
  });
  worker.join();

  fixture.run_ctx.nodes.ops.maintain();
  REQUIRE(follower == 5.0);
  REQUIRE(counterFollows == 1);
  REQUIRE(setEvents == 0);
  exports.unobserveParameters(token);
}

TEST(ExportLinks_AutoReconnectBroken, RuntimeFixture,
     "Разорванная после удаления узла ссылка автоматически восстанавливается "
     "при появлении цели с тем же путём.") {
  auto &nodes = fixture.run_ctx.nodes;
  const auto type =
      fixture.run_ctx.blueprints.addComposition("Look", composeLook);
  const auto look = nodes.builder.add(fixture.root, type);
  double dummy = 0.0;
  (void)dummy;

  Palette palette;
  const ExportId scene =
      fixture.build(fixture.root).param("scene", palette.scene);
  ExportsView view{nodes};

  // Option 2 rule: upfront link to non-existent path is still refused
  REQUIRE(!view.link(scene, "/NoSuchNode/bg"));

  REQUIRE(view.link(scene, "/Look/palette/bg"));
  REQUIRE(palette.scene == "#1b1b1f");

  int linkEvents = 0;
  int followEvents = 0;
  const auto token =
      nodes.exports.observeParameters([&](ExportId id, ParamChange change) {
        if (id != scene)
          return;
        if (change == ParamChange::Link)
          ++linkEvents;
        if (change == ParamChange::Follow)
          ++followEvents;
      });

  nodes.ops.destroyBranch(look);
  REQUIRE(view.link(scene) && view.link(scene)->target == InvalidExportId);
  REQUIRE(nodes.exports.hasBrokenLinks());
  REQUIRE(palette.scene == "#1b1b1f");

  // Unrelated build keeps the link broken
  auto other = fixture.build(fixture.root).branch("other");
  nodes.ops.maintain();
  REQUIRE(view.link(scene) && view.link(scene)->target == InvalidExportId);
  REQUIRE(other.id() != InvalidNodeId);

  // Rebuild /Look -> broken link automatically reconnects without emitting
  // ParamChange::Link
  const auto rebuilt = nodes.builder.add(fixture.root, type);
  nodes.ops.maintain();
  REQUIRE(view.link(scene) && view.link(scene)->target != InvalidExportId);
  REQUIRE(!nodes.exports.hasBrokenLinks());
  REQUIRE(linkEvents == 0);
  REQUIRE(followEvents == 1);
  nodes.exports.unobserveParameters(token);
  nodes.ops.destroyBranch(rebuilt);
}

TEST(Pipeline_AfterRunHooks, RuntimeFixture,
     "Pipeline::addAfterRun вызывает хуки после стадий и позволяет безопасное "
     "удаление по токену.") {
  struct NoopStage final : PipelineAPI {
    int runs = 0;
    void run() override { ++runs; }
  } stage;
  Pipeline pipeline;
  pipeline.setStages({&stage});

  int hooks = 0;
  uint64_t token1 = 0;
  token1 = pipeline.addAfterRun([&] {
    REQUIRE(stage.runs == 1);
    ++hooks;
    pipeline.removeAfterRun(token1);
  });
  const uint64_t token2 = pipeline.addAfterRun([&] { ++hooks; });

  pipeline.run();
  REQUIRE(hooks == 2);
  pipeline.run();
  REQUIRE(hooks == 3);
  pipeline.removeAfterRun(token2);
  pipeline.run();
  REQUIRE(hooks == 3);
}

} // namespace Lattice
