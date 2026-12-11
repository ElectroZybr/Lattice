#include <string>
#include <type_traits>
#include <vector>

#include <Lattice/Composition.hpp>
#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

namespace Lattice::KernelFixesTests {
namespace {

struct ReallocatingTarget {
  int64_t value = 42;
};

struct ReallocatingOwner {
  NodeId root = InvalidNodeId;
  NodeSystem *nodes = nullptr;
  int64_t value = 0;
  std::vector<int> scratch;

  ParamResult setAndAddExports(const int64_t &next) {
    value = next;
    // Grow exports_ enough to force std::vector reallocation during connect().
    for (int i = 0; i < 64; ++i) {
      scratch.push_back(i);
      ::NodeBuild{root, *nodes}.param(std::format("extra_{}", i),
                                      scratch.back());
    }
    return {};
  }
};

struct ActionHost {
  NodeId root = InvalidNodeId;
  NodeSystem *nodes = nullptr;
  int calls = 0;
  bool selfDestroy = false;

  void addActionsAndRun(ActionContext &) {
    ++calls;
    for (int i = 0; i < 64; ++i)
      ::NodeBuild{root, *nodes}.action(std::format("dyn_{}", i),
                                       [](ActionContext &) {});
    if (selfDestroy) {
      // Remove this node while its own action is executing.
      const NodeId self = nodes->registry.find(
          "host", root, nodes->blueprints.id<ActionHost>());
      if (self != InvalidNodeId)
        nodes->ops.destroyBranch(self);
    }
  }
};

struct ExportCheckOnRetire {
  NodeSystem *nodes = nullptr;
  ExportId paramId = InvalidExportId;
  bool *sawLiveInDtor = nullptr;

  ~ExportCheckOnRetire() {
    if (nodes && paramId != InvalidExportId && sawLiveInDtor) {
      const auto *entry = nodes->exports.get(paramId);
      *sawLiveInDtor = entry && entry->owner != InvalidNodeId;
    }
  }
};

struct SlotChild;
struct SlotImplA;

struct SlotSubtreeState {
  static inline SlotChild *child = nullptr;
  static inline SlotImplA *impl = nullptr;
};

struct SlotChild {
  bool ready = true;
  int retireCalls = 0;
  ~SlotChild() {
    if (SlotSubtreeState::child == this)
      SlotSubtreeState::child = nullptr;
  }
};

struct SlotImplA {
  SlotChild &child;
  bool ready = true;
  int retireCalls = 0;
  explicit SlotImplA(SlotChild &c) : child(c) {}
  ~SlotImplA() {
    if (SlotSubtreeState::impl == this)
      SlotSubtreeState::impl = nullptr;
  }
};

struct SlotImplB {
  int v = 2;
};

Ref<SlotImplB> composeSlotB(NodeBuild &s) {
  return s.construct<SlotImplB>().ref();
}

Ref<SlotImplA> composeSlotA(NodeBuild &slot) {
  auto child = slot.emplace<SlotChild>("child");
  child->ready = false;
  child.onRetire([](SlotChild &c) { ++c.retireCalls; });
  child.readyToDestroy([](const SlotChild &c) { return c.ready; });
  SlotSubtreeState::child = child.get();
  auto impl = slot.construct<SlotImplA>(child);
  impl.onRetire([](SlotImplA &s) { ++s.retireCalls; });
  impl.readyToDestroy([](const SlotImplA &s) { return s.ready; });
  SlotSubtreeState::impl = impl.get();
  return impl.ref();
}

Ref<SlotImplA> composeSlotA2(NodeBuild &slot) {
  auto c = slot.emplace<SlotChild>("new_child");
  return slot.construct<SlotImplA>(c).ref();
}

struct FocusWatcher {
  int called = 0;
  NodeSystem *nodes = nullptr;
  NodeId targetToDestroy = InvalidNodeId;
};

struct Item {
  int v = 0;
};

struct AmbiguousQueryA {};
struct AmbiguousQueryB {};

struct MaintainDestroySelf {
  NodeSystem *nodes = nullptr;
  NodeId selfId = InvalidNodeId;
  bool caught = false;
  bool ready = false;
};

} // namespace

TEST(KernelFixes_ParamBuildIsMoveOnly, Fixture,
     "ParamBuild должен быть некопируемым и перемещаемым.") {
  static_assert(!std::is_copy_constructible_v<ParamBuild<int>>);
  static_assert(!std::is_copy_assignable_v<ParamBuild<int>>);
  static_assert(std::is_move_constructible_v<ParamBuild<int>>);
  REQUIRE(true);
}

TEST(KernelFixes_ExportsConnectSurvivesReallocation, RuntimeFixture,
     "Exports::connect не должен держать висячие ссылки в exports_ при "
     "реаллокации внутри сеттера.") {
  auto &nodes = fixture.run_ctx.nodes;
  auto root = fixture.build(fixture.root);

  auto target = root.emplace<ReallocatingTarget>("target");
  const ExportId to = target.param("value", &ReallocatingTarget::value);

  auto owner = root.emplace<ReallocatingOwner>("owner");
  owner->root = fixture.root;
  owner->nodes = &nodes;
  owner->scratch.reserve(128);
  const ExportId from = owner.param("value", &ReallocatingOwner::value,
                                    &ReallocatingOwner::setAndAddExports);

  REQUIRE(nodes.exports.link(from, to, "target/value"));
  REQUIRE(owner->value == 42);
  REQUIRE(nodes.exports.link(from) != nullptr);
  REQUIRE(nodes.exports.link(from)->target == to);
}

TEST(KernelFixes_ResolvedExportInvokeSurvivesActionReallocationAndSelfDelete,
     RuntimeFixture,
     "ResolvedExport::invoke должен переживать добавление новых action и "
     "удаление владельца внутри вызова.") {
  auto &nodes = fixture.run_ctx.nodes;
  auto root = fixture.build(fixture.root);
  auto host = root.emplace<ActionHost>("host");
  host->root = fixture.root;
  host->nodes = &nodes;
  host->selfDestroy = true;
  const ExportId id = host.action("run", &ActionHost::addActionsAndRun);

  const ResolvedExport resolved = root.exports().resolveExport(id);
  REQUIRE(resolved);
  ActionContext ctx{host.id()};
  resolved.invoke(resolved.object, ctx, {});
  REQUIRE(!nodes.registry.get(host.id()));
}

TEST(KernelFixes_DestroyBranchRemovesExportsBeforeRetireAndDtor, RuntimeFixture,
     "destroyBranch должен снимать экспорты и таргеты до onRetire и "
     "деструктора.") {
  auto &nodes = fixture.run_ctx.nodes;
  bool retiredBeforeDtor = false;
  bool sawLiveInRetire = true;
  bool sawLiveInDtor = true;

  {
    auto root = fixture.build(fixture.root);
    auto branch = root.branch("victim");
    auto obj = branch.construct<ExportCheckOnRetire>();
    obj->nodes = &nodes;
    obj->sawLiveInDtor = &sawLiveInDtor;
    int64_t field = 1;
    obj->paramId = obj.param("x", field);
    obj.onRetire([&](ExportCheckOnRetire &self) {
      const auto *entry = nodes.exports.get(self.paramId);
      sawLiveInRetire = entry && entry->owner != InvalidNodeId;
      retiredBeforeDtor = true;
    });
    nodes.ops.destroyBranch(branch.id());
  }

  REQUIRE(retiredBeforeDtor);
  REQUIRE(!sawLiveInRetire);
  REQUIRE(!sawLiveInDtor);
}

TEST(KernelFixes_SlotRemovalDropsChoiceParamWithoutUAF, RuntimeFixture,
     "Удаление слота снимает его choice-параметр с родителя; последующее "
     "создание слотов не оставляет висячих указателей.") {
  auto &nodes = fixture.run_ctx.nodes;
  fixture.run_ctx.blueprints.addImplementation(
      implementation<SlotImplB, composeSlotB>("SlotUaf::B"));

  auto root = fixture.build(fixture.root);
  auto first = root.addSlot<SlotImplB>("s1");
  const ExportId firstParam = nodes.exports.find(fixture.root, "s1");
  REQUIRE(firstParam != InvalidExportId);

  nodes.builder.del(fixture.root, first.id());
  nodes.ops.maintain();

  // Param on parent must already be dropped when slot node went away.
  const auto *entry = nodes.exports.get(firstParam);
  REQUIRE((!entry || entry->owner == InvalidNodeId));

  // Creating another slot erases dead SlotPoint records cleanly.
  auto second = root.addSlot<SlotImplB>("s2");
  REQUIRE(second.valid());
  REQUIRE(nodes.exports.find(fixture.root, "s2") != InvalidExportId);
}

TEST(KernelFixes_SlotReplacementRetiresSubtreeConsumersAndWaitsReadiness,
     RuntimeFixture,
     "Замена слота учитывает внешних потребителей его детей и готовность детей "
     "через readyToDestroy.") {
  auto &nodes = fixture.run_ctx.nodes;
  SlotSubtreeState::child = nullptr;
  SlotSubtreeState::impl = nullptr;
  struct ReadyGuard {
    ~ReadyGuard() {
      if (SlotSubtreeState::child)
        SlotSubtreeState::child->ready = true;
    }
  } guard;
  nodes.blueprints.addImplementation(
      implementation<SlotImplA, composeSlotA>("SlotSubtree::A"));
  nodes.blueprints.addImplementation(
      implementation<SlotImplA, composeSlotA2>("SlotSubtree::B"));

  auto root = fixture.build(fixture.root);
  auto slot = root.addSlot<SlotImplA>("slot");
  REQUIRE(slot.select("A"));
  REQUIRE(SlotSubtreeState::child != nullptr);

  // External consumer depends on the child of the slot, not the slot node.
  const NodeId extId = nodes.factory.folder(fixture.root, "ext");
  const BlueprintId childBp = nodes.blueprints.id<SlotChild>();
  const NodeId childId = nodes.registry.find("child", slot.id(), childBp);
  REQUIRE(childId != InvalidNodeId);
  const uint64_t childGen = nodes.registry.generation(childId);
  nodes.dependencies.retain(extId, childId);

  // Selecting B retires extId and asks A + child to retire; returns false while
  // child is not ready.
  REQUIRE(!slot.select("B"));
  REQUIRE(nodes.registry.require(extId).state == NodeState::Retiring);
  REQUIRE(SlotSubtreeState::impl->retireCalls == 1);
  REQUIRE(SlotSubtreeState::child->retireCalls == 1);

  nodes.ops.maintain();
  REQUIRE(nodes.registry.get(extId) == nullptr);
  // Child is still not ready -> slot still holds A
  REQUIRE(nodes.registry.find("child", slot.id(), childBp) == childId);
  REQUIRE(nodes.registry.generation(childId) == childGen);

  SlotSubtreeState::child->ready = true;
  nodes.ops.maintain();
  REQUIRE(nodes.registry.find("child", slot.id(), childBp) == InvalidNodeId);
  const NodeId newChildId =
      nodes.registry.find("new_child", slot.id(), childBp);
  REQUIRE(newChildId != InvalidNodeId);
  REQUIRE((newChildId != childId ||
           nodes.registry.generation(newChildId) != childGen));
}

TEST(KernelFixes_ContextNotifyChangesSkipsDestroyedObserver, RuntimeFixture,
     "NodeContext::notifyChanges не должен вызывать колбек наблюдателя, "
     "удалённого предыдущим колбеком.") {
  auto &nodes = fixture.run_ctx.nodes;
  auto root = fixture.build(fixture.root);
  root.candidates<Item>();
  auto item1 = root.emplace<Item>("i1");
  auto item2 = root.emplace<Item>("i2");
  (void)item2;
  auto f = root.focus<Item>();
  f.set(item1.ref());

  auto b1 = root.branch("w1");
  auto w1 = b1.construct<FocusWatcher>();
  auto b2 = root.branch("w2");
  auto w2 = b2.construct<FocusWatcher>();

  bool secondCalled = false;
  f.onChange(w1.ref(), [target = b2.id(), &nodes](FocusWatcher &self,
                                                  const Focus<Item> &) {
    ++self.called;
    nodes.ops.destroyBranch(target);
  });
  f.onChange(w2.ref(),
             [&](FocusWatcher &, const Focus<Item> &) { secondCalled = true; });

  f.set(item2.ref());
  nodes.ops.maintain();
  REQUIRE(w1->called == 1);
  REQUIRE(!secondCalled);
  REQUIRE(!nodes.registry.get(b2.id()));
}

TEST(KernelFixes_AmbiguityErrorsListCandidates, RuntimeFixture,
     "Неоднозначность в findLinked, NodeConfigure::focus, NodeQuery::find и "
     "Blueprints::resolve перечисляет кандидатов.") {
  auto &nodes = fixture.run_ctx.nodes;
  auto root = fixture.build(fixture.root);

  // 1. Ambiguous segment in ExportsView::findLinked (/dup/x)
  auto d1 = root.emplace<AmbiguousQueryA>("dup");
  int x1 = 1;
  d1.param("x", x1);
  auto d2 = root.emplace<AmbiguousQueryB>("dup");
  int x2 = 2;
  d2.param("x", x2);
  int dst = 0;
  const ExportId dstId = root.param("dst", dst);
  const auto linkRes = root.exports().link(dstId, "/dup/x");
  REQUIRE(!linkRes);
  REQUIRE(linkRes.rejection().expected.size() == 2);

  // 2. NodeQuery::find lists candidates
  bool queryThrew = false;
  try {
    nodes.query.find(fixture.root, nodes.blueprints.id<AmbiguousQueryA>(),
                     "dup");
  } catch (const ExceptionBase &) {
  }
  // Two nodes providing Item with same name via two blueprints
  struct BaseType {
    virtual ~BaseType() = default;
  };
  struct Derived1 final : BaseType {};
  struct Derived2 final : BaseType {};
  auto c1 = root.emplace<Derived1, BaseType>("same");
  auto c2 = root.emplace<Derived2, BaseType>("same");
  (void)c1;
  (void)c2;
  try {
    nodes.query.find(fixture.root, nodes.blueprints.id<BaseType>(), "same");
  } catch (const ExceptionBase &e) {
    queryThrew = true;
    const std::string msg = e.what();
    REQUIRE(msg.find("Derived1") != std::string::npos);
    REQUIRE(msg.find("Derived2") != std::string::npos);
  }
  REQUIRE(queryThrew);

  const BlueprintId bp = nodes.blueprints.addComposition(
      "AmbiguousCfg",
      [](NodeBuild b) {
        b.candidates<Item>();
        b.emplace<Item>("first", 1);
        b.emplace<Item>("second", 2);
      },
      [](NodeConfigure b) { (void)b.focus<Item>(); });
  bool cfgThrew = false;
  try {
    nodes.builder.add(fixture.root, bp, "amb");
  } catch (const ExceptionBase &e) {
    cfgThrew = true;
    const std::string msg = e.what();
    REQUIRE(msg.find("first") != std::string::npos);
    REQUIRE(msg.find("second") != std::string::npos);
  }
  REQUIRE(cfgThrew);

  // 3. Blueprints::resolve lists all N > 2 matches
  nodes.blueprints.addComposition("Ns1::SameBp", [](NodeBuild) {});
  nodes.blueprints.addComposition("Ns2::SameBp", [](NodeBuild) {});
  nodes.blueprints.addComposition("Ns3::SameBp", [](NodeBuild) {});
  bool bpThrew = false;
  try {
    nodes.blueprints.resolve("SameBp");
  } catch (const ExceptionBase &e) {
    bpThrew = true;
    const std::string msg = e.what();
    REQUIRE(msg.find("Ns1::SameBp") != std::string::npos);
    REQUIRE(msg.find("Ns2::SameBp") != std::string::npos);
    REQUIRE(msg.find("Ns3::SameBp") != std::string::npos);
  }
  REQUIRE(bpThrew);
}

TEST(KernelFixes_ClearContentsFromOwnOnMaintainThrowsInsteadOfDeadlock,
     RuntimeFixture,
     "Синхронное уничтожение узла из его собственного onMaintain бросает "
     "исключение вместо вечного ожидания.") {
  auto &nodes = fixture.run_ctx.nodes;
  auto root = fixture.build(fixture.root);
  auto obj = root.emplace<MaintainDestroySelf>("self");
  obj->nodes = &nodes;
  obj->selfId = obj.id();
  obj.readyToDestroy(
      [](const MaintainDestroySelf &self) { return self.ready; });
  obj.onMaintain([](MaintainDestroySelf &self) {
    try {
      self.nodes->ops.destroyBranch(self.selfId);
    } catch (const ExceptionBase &) {
      self.caught = true;
    }
  });

  nodes.ops.maintain();
  REQUIRE(obj->caught);
  obj->ready = true;
}

} // namespace Lattice::KernelFixesTests
