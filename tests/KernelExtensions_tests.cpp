#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <Lattice/Composition.hpp>
#include <Lattice/Lattice.hpp>
#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

namespace Lattice::KernelExtensionsTests {
namespace {

struct Counter {
  int64_t raw = 10;
  std::string mode = "fast";
  Revision rev;
  std::thread::id lastThread;

  int64_t doubled() const { return raw * 2; }

  ParamResult setDoubled(const int64_t &v) {
    lastThread = std::this_thread::get_id();
    if (v % 2 != 0)
      return reject(ParamError::Invalid, "must be even");
    raw = v / 2;
    return {};
  }

  std::string getMode() const { return mode; }

  ParamResult setMode(const std::string &next) {
    lastThread = std::this_thread::get_id();
    if (next != "fast" && next != "accurate")
      return reject(ParamError::Choice, "unknown mode");
    mode = next;
    return {};
  }

  std::vector<std::string> modeOptions() const { return {"fast", "accurate"}; }
};

struct WorkerQueue {
  std::thread worker;
  std::mutex mutex;
  std::function<void()> pending;
  bool hasWork = false;
  bool stop = false;

  WorkerQueue() {
    worker = std::thread([this] {
      while (true) {
        std::function<void()> task;
        {
          std::unique_lock lock(mutex);
          if (stop && !hasWork)
            return;
          if (hasWork) {
            task = std::move(pending);
            hasWork = false;
          }
        }
        if (task)
          task();
        else
          std::this_thread::yield();
      }
    });
  }

  ~WorkerQueue() {
    {
      std::lock_guard lock(mutex);
      stop = true;
    }
    if (worker.joinable())
      worker.join();
  }

  std::thread::id threadId() const { return worker.get_id(); }

  void call(const std::function<void()> &work) {
    std::atomic<bool> done{false};
    {
      std::lock_guard lock(mutex);
      pending = [&] {
        work();
        done.store(true, std::memory_order_release);
      };
      hasWork = true;
    }
    while (!done.load(std::memory_order_acquire))
      std::this_thread::yield();
  }
};

struct Camera {
  std::string name;
  explicit Camera(std::string n = {}) : name(std::move(n)) {}
};

struct Scene {
  int id = 1;
};

struct Viewport {
  Scene &scene;
  Camera *activeCamera = nullptr;
  std::vector<Camera *> visibleCameras;
  std::vector<std::string> candidateNames;
  std::vector<std::string> candidatePaths;
  int configuredCount = 0;

  explicit Viewport(Scene &s) : scene(s) {}
};

} // namespace

TEST(AccessorParams_ReadOnlyGetterSetterOptionsAndExecuteOn, RuntimeFixture,
     "ObjectBuild::param с геттером/сеттером/вариантами и executeOn работает "
     "без прямого доступа к Exports и запрещает .range() на accessor.") {
  auto &nodes = fixture.run_ctx.nodes;
  auto root = fixture.build(fixture.root);
  auto q = root.emplace<WorkerQueue>("queue");
  auto obj = root.emplace<Counter>("counter");
  obj.executeOn(q.ref());

  const ExportId roId = obj.param("doubled_ro", &Counter::doubled);
  const ExportId rwId =
      obj.param("doubled", &Counter::doubled, &Counter::setDoubled);
  const ExportId optId = obj.param("mode", &Counter::getMode, &Counter::setMode,
                                   &Counter::modeOptions);
  const ExportId lambdaId =
      obj.param("tripled", [](const Counter &c) { return c.raw * 3; });

  int64_t nodeCounter = 5;
  const ExportId nodeRo =
      root.param("node_val", [&]() { return nodeCounter + 1; });
  const ExportId nodeRw = root.param(
      "node_rw", [&]() { return nodeCounter; },
      [&](const int64_t &v) -> ParamResult {
        nodeCounter = v;
        return {};
      });

  ExportsView view = root.exports();
  REQUIRE(view.locked(roId));
  REQUIRE(view.locked(lambdaId));
  REQUIRE(view.locked(nodeRo));
  REQUIRE(!view.locked(rwId));
  REQUIRE(!view.locked(nodeRw));

  REQUIRE(view.value(roId).value().get<int64_t>() == 20);
  REQUIRE(view.value(lambdaId).value().get<int64_t>() == 30);
  REQUIRE(view.value(nodeRo).value().get<int64_t>() == 6);

  // Read-only accessor rejects writes
  REQUIRE(!nodes.exports.set(roId, int64_t(40)));
  REQUIRE(!nodes.exports.set(nodeRo, int64_t(40)));

  // Setter runs on the queue thread
  REQUIRE(!nodes.exports.set(rwId, int64_t(15)));
  REQUIRE(nodes.exports.set(rwId, int64_t(24)));
  REQUIRE(obj->raw == 12);
  REQUIRE(obj->lastThread == q->threadId());

  // Options are exposed in rules
  const auto rules = view.rules(optId);
  REQUIRE(rules.choices.size() == 2);
  REQUIRE(rules.choices[0].get<std::string>() == "fast");
  REQUIRE(rules.choices[1].get<std::string>() == "accurate");
  REQUIRE(nodes.exports.set(optId, std::string("accurate")));
  REQUIRE(obj->mode == "accurate");
  REQUIRE(obj->lastThread == q->threadId());

  // Node param setter
  REQUIRE(nodes.exports.set(nodeRw, int64_t(99)));
  REQUIRE(nodeCounter == 99);
  REQUIRE(view.value(nodeRo).value().get<int64_t>() == 100);

  // Rules like range() on accessor throw clearly
  bool rangeThrew = false;
  try {
    obj.param("bad", &Counter::doubled).range(0, 100);
  } catch (const ExceptionBase &) {
    rangeThrew = true;
  }
  REQUIRE(rangeThrew);
}

TEST(Revision_WatchNotifiesObserversAndFollowersOnMaintain, RuntimeFixture,
     "Revision::bump() с ParamBuild::watch() доставляет ParamChange::Follow и "
     "толкает ссылки при maintain().") {
  auto &nodes = fixture.run_ctx.nodes;
  auto root = fixture.build(fixture.root);
  auto obj = root.emplace<Counter>("counter");
  const ExportId src = obj.param("doubled", &Counter::doubled).watch(obj->rev);
  int64_t mirror = 0;
  const ExportId mirrorId = root.param("mirror", mirror);
  REQUIRE(nodes.exports.link(mirrorId, src, "doubled"));
  REQUIRE(mirror == 20);

  std::vector<std::pair<ExportId, ParamChange>> changes;
  const auto token =
      root.exports().observeParameters([&](ExportId id, ParamChange change) {
        changes.emplace_back(id, change);
      });

  nodes.ops.maintain();
  REQUIRE(changes.empty());

  std::thread updater([&] {
    obj->raw = 25;
    obj->rev.bump();
  });
  updater.join();

  nodes.ops.maintain();
  REQUIRE(mirror == 50);
  REQUIRE((changes == std::vector<std::pair<ExportId, ParamChange>>{
                          {src, ParamChange::Follow},
                          {mirrorId, ParamChange::Follow},
                      }));
  root.exports().unobserveParameters(token);
}

TEST(Context_CandidatesFromAndNodeConfigureHelpers, RuntimeFixture,
     "candidatesFrom заимствует кандидатов из другой ветки, а NodeConfigure "
     "предоставляет name(), path(), candidates() и candidateNodes() без "
     "закрепления единственного кандидата.") {
  auto &nodes = fixture.run_ctx.nodes;

  const BlueprintId sceneBp = fixture.run_ctx.blueprints.addComposition(
      "TestScene", [](NodeBuild scene) {
        scene.candidates<Camera>();
        scene.constructShared<Scene>();
        scene.emplace<Camera>("front", "front");
      });

  const BlueprintId vpBp = fixture.run_ctx.blueprints.addComposition(
      "TestViewport",
      [](NodeBuild vp) {
        auto scene = vp.mount<Scene>();
        vp.candidatesFrom<Camera>(scene);
        vp.focus<Camera>();
        vp.construct<Viewport>(scene);
      },
      [](NodeConfigure vp) {
        auto *self = vp.self<Viewport>();
        ++self->configuredCount;
        self->candidateNames.clear();
        self->candidatePaths.clear();
        for (auto [cam, camNode] : vp.candidateNodes<Camera>()) {
          self->candidateNames.push_back(std::string(camNode.name()));
          self->candidatePaths.push_back(camNode.path());
        }
        self->visibleCameras = vp.candidates<Camera>();
        try {
          self->activeCamera = vp.focus<Camera>();
        } catch (const ExceptionBase &) {
          self->activeCamera = nullptr;
        }
      });

  const NodeId sceneId = nodes.builder.add(fixture.root, sceneBp, "scene");
  const NodeId vpId = nodes.builder.add(fixture.root, vpBp, "viewport");
  auto *vp = static_cast<Viewport *>(nodes.registry.require(vpId).object.ptr);

  REQUIRE(vp->visibleCameras.size() == 1);
  REQUIRE(vp->candidateNames == std::vector<std::string>{"front"});
  REQUIRE(vp->candidatePaths ==
          std::vector<std::string>{"Root/TestScene:scene/Camera:front"});
  REQUIRE(vp->activeCamera != nullptr);
  REQUIRE(vp->activeCamera->name == "front");

  // Add second camera to Scene -> Viewport's configure wakes up
  const int before = vp->configuredCount;
  fixture.build(sceneId).emplace<Camera>("top", "top");
  nodes.ops.maintain();
  REQUIRE(vp->configuredCount > before);
  REQUIRE(vp->visibleCameras.size() == 2);
  REQUIRE(vp->candidateNames == (std::vector<std::string>{"front", "top"}));

  // Explicit choice on Viewport picks top camera
  const ExportId choiceParam = nodes.exports.find(vpId, "camera");
  REQUIRE(choiceParam != InvalidExportId);
  REQUIRE(nodes.exports.set(choiceParam, std::string("top")));
  nodes.ops.maintain();
  REQUIRE(vp->activeCamera != nullptr);
  REQUIRE(vp->activeCamera->name == "top");

  // Removing Scene clears borrowed candidates and retires Viewport (via mount)
  nodes.builder.del(fixture.root, sceneId);
  nodes.ops.maintain();
  REQUIRE(!nodes.registry.get(sceneId));
  REQUIRE(!nodes.registry.get(vpId));
}

TEST(Views_ExposeUnitsBuildsAndMutations, RuntimeFixture,
     "ExportsView, TreeView и MutationsView предоставляют операции без "
     "прямого доступа к NodeSystem.") {
  auto root = fixture.build(fixture.root);
  auto exports = root.exports();
  auto tree = root.tree();
  auto mutations = root.mutations();

  int buildCallbacks = 0;
  const uint64_t buildToken = tree.observeBuilds([&] { ++buildCallbacks; });
  int paramEvents = 0;
  const uint64_t paramToken =
      exports.observeParameters([&](ExportId, ParamChange) { ++paramEvents; });
  int mutationEvents = 0;
  const uint64_t mutToken =
      mutations.observe([&](const MutationEvent &) { ++mutationEvents; });

  auto obj = root.emplace<Counter>("c");
  const ExportId p = obj.param("raw", &Counter::raw).unit("au");
  REQUIRE(exports.find(obj.id(), "raw") == p);
  REQUIRE(exports.owner(p) == obj.id());
  REQUIRE(exports.unitCount() >= 1);
  REQUIRE(exports.unitSymbol(p) == "au");
  REQUIRE(exports.size() > p);
  REQUIRE(tree.generation(obj.id()) >= 1);

  const uint16_t customUnit = exports.internUnit("nm");
  exports.setUnit(p, customUnit);
  REQUIRE(exports.unitSymbol(p) == "nm");

  REQUIRE(fixture.run_ctx.nodes.exports.set(p, int64_t(77)));
  REQUIRE(paramEvents == 1);
  REQUIRE(mutationEvents == 1);

  fixture.run_ctx.nodes.ops.maintain();
  REQUIRE(buildCallbacks >= 1);

  mutations.unobserve(mutToken);
  exports.unobserveParameters(paramToken);
  tree.unobserveBuilds(buildToken);
}

} // namespace Lattice::KernelExtensionsTests
