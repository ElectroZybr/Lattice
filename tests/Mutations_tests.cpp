#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

#include <Lattice/Lattice.hpp>

#include <deque>
#include <functional>
#include <string>
#include <variant>
#include <vector>

namespace Lattice {

namespace {

struct ParamsObject {
  double dt = 0.1;
  std::string bg = "#111111";
  std::string scene = "#222222";
  std::string followed = "#333333";
  int custom = 5;

  ParamResult setCustom(const int &next) {
    if (next < 0)
      return reject(ParamError::Invalid, "must be non-negative");
    custom = next;
    return {};
  }
};

struct Device {
  std::string kind;
  explicit Device(std::string k) : kind(std::move(k)) {}
};

struct Renderer {
  virtual ~Renderer() = default;
  virtual std::string name() const = 0;
};

struct HardwareRenderer final : Renderer {
  std::string name() const override { return "Hardware"; }
};

struct SoftwareRenderer final : Renderer {
  std::string name() const override { return "Software"; }
};

auto composeHardware(NodeBuild &slot) {
  return slot.construct<HardwareRenderer, Renderer>();
}

auto composeSoftware(NodeBuild &slot) {
  return slot.construct<SoftwareRenderer, Renderer>();
}

} // namespace

TEST(Mutations_ParamsLinksRangesAndRejections, RuntimeFixture,
     "Хук мутаций фиксирует до/после для записей, ссылок и диапазонов, "
     "игнорируя отказы и Follow.") {
  auto &nodes = fixture.run_ctx.nodes;
  ParamsObject obj;
  auto root = fixture.build(fixture.root);
  const ExportId dt = root.param("dt", obj.dt).range(0.01, 1.0);
  const ExportId bg = root.param("bg", obj.bg);
  const ExportId scene = root.param("scene", obj.scene);
  const ExportId custom =
      root.param("custom", obj.custom).setter([&](const int &v) {
        return obj.setCustom(v);
      });
  const ExportId followed = root.param("followed", obj.followed).follows("bg");
  (void)followed;

  std::vector<MutationEvent> events;
  const uint64_t token = nodes.mutations.observe(
      [&](const MutationEvent &ev) { events.push_back(ev); });
  REQUIRE(events.empty());

  // Rejected writes must not emit anything.
  REQUIRE(!nodes.exports.set(dt, Value{5.0}));
  REQUIRE(!nodes.exports.set(custom, Value{-1}));
  REQUIRE(events.empty());

  // Plain/ranged set
  REQUIRE(nodes.exports.set(dt, Value{0.25}));
  REQUIRE(events.size() == 1);
  const auto &dtMut = std::get<ParamMutation>(events.back());
  REQUIRE(dtMut.id == dt && dtMut.owner == fixture.root &&
          dtMut.exportName == "dt");
  REQUIRE(dtMut.before.value.get<double>() == 0.1);
  REQUIRE(dtMut.after.value.get<double>() == 0.25);
  REQUIRE(!dtMut.rangeChanged && !dtMut.linkChanged);

  // Custom setter
  REQUIRE(nodes.exports.set(custom, Value{12}));
  REQUIRE(std::get<ParamMutation>(events.back()).before.value.get<int64_t>() ==
          5);
  REQUIRE(std::get<ParamMutation>(events.back()).after.value.get<int64_t>() ==
          12);

  // Link & Follow (bg write should emit once for bg, NOT for followed)
  events.clear();
  ExportsView view{nodes};
  REQUIRE(view.set(nodes.exports.resolve(scene), Value{"&bg"}));
  REQUIRE(events.size() == 1);
  const auto &linkMut = std::get<ParamMutation>(events.back());
  REQUIRE(linkMut.id == scene && linkMut.linkChanged);
  REQUIRE(!linkMut.before.link.has_value());
  REQUIRE(linkMut.before.value.get<std::string>() == "#222222");
  REQUIRE(linkMut.after.link == "bg");
  REQUIRE(linkMut.after.value.get<std::string>() == "#111111");

  events.clear();
  REQUIRE(nodes.exports.set(bg, Value{"#abcdef"}));
  REQUIRE(events.size() == 1);
  REQUIRE(std::get<ParamMutation>(events.back()).id == bg);

  // Unlink
  events.clear();
  nodes.exports.unlink(scene);
  REQUIRE(events.size() == 1);
  const auto &unlinkMut = std::get<ParamMutation>(events.back());
  REQUIRE(unlinkMut.id == scene && unlinkMut.linkChanged);
  REQUIRE(unlinkMut.before.link == "bg");
  REQUIRE(!unlinkMut.after.link.has_value());
  REQUIRE(unlinkMut.after.value.get<std::string>() == "#abcdef");

  // Range override + value atomically in one ParamMutation
  events.clear();
  REQUIRE(view.setRange(dt, ParamRange{Value{0.05}, Value{2.0}}, Value{1.5}));
  REQUIRE(events.size() == 1);
  const auto &rangeMut = std::get<ParamMutation>(events.back());
  REQUIRE(rangeMut.id == dt && rangeMut.rangeChanged);
  REQUIRE(!rangeMut.before.rangeOverride.has_value());
  REQUIRE(rangeMut.before.value.get<double>() == 0.25);
  REQUIRE(rangeMut.after.rangeOverride.has_value());
  REQUIRE((*rangeMut.after.rangeOverride)[1].get<double>() == 2.0);
  REQUIRE(rangeMut.after.value.get<double>() == 1.5);

  // Reset range
  events.clear();
  REQUIRE(view.resetRange(dt, Value{0.5}));
  REQUIRE(events.size() == 1);
  const auto &resetMut = std::get<ParamMutation>(events.back());
  REQUIRE(resetMut.rangeChanged);
  REQUIRE(resetMut.before.rangeOverride.has_value());
  REQUIRE(!resetMut.after.rangeOverride.has_value());
  REQUIRE(resetMut.after.value.get<double>() == 0.5);

  // Export reset() does not mutate value and does not emit ParamMutation
  events.clear();
  nodes.exports.reset(dt);
  REQUIRE(events.empty());

  nodes.mutations.unobserve(token);
}

TEST(Mutations_ExecuteOnPostAndCall, RuntimeFixture,
     "Параметры с executeOn(call/post) корректно снимают состояние до и после "
     "записи.") {
  auto &nodes = fixture.run_ctx.nodes;
  auto queue = std::make_shared<std::deque<std::function<void()>>>();
  const auto drain = [queue] {
    while (!queue->empty()) {
      auto work = std::move(queue->front());
      queue->pop_front();
      work();
    }
  };

  const NodeId child = nodes.factory.folder(fixture.root, "sim");
  ParamsObject obj;
  nodes.exports.executeOn(
      child,
      [drain](const std::function<void()> &work) {
        drain();
        work();
      },
      [queue](std::function<void()> work) {
        queue->push_back(std::move(work));
      });
  auto node = fixture.build(child);
  const ExportId dt = node.param("dt", obj.dt);

  std::vector<MutationEvent> events;
  const uint64_t token = nodes.mutations.observe(
      [&](const MutationEvent &ev) { events.push_back(ev); });

  REQUIRE(nodes.exports.set(dt, Value{0.42}));
  REQUIRE(events.size() == 1);
  const auto &mut = std::get<ParamMutation>(events.back());
  REQUIRE(mut.before.value.get<double>() == 0.1);
  REQUIRE(mut.after.value.get<double>() == 0.42);
  REQUIRE(obj.dt == 0.42);

  nodes.mutations.unobserve(token);
  nodes.ops.destroyBranch(child);
}

TEST(Mutations_ChoicesFocusAndSlot, RuntimeFixture,
     "Переключение Focus и реализации Slot фиксируется как ParamMutation.") {
  auto &nodes = fixture.run_ctx.nodes;
  nodes.blueprints.addImplementation(
      implementation<Renderer, composeHardware>("Hardware"));
  nodes.blueprints.addImplementation(
      implementation<Renderer, composeSoftware>("Software"));

  auto root = fixture.build(fixture.root);
  auto cpu = root.emplaceShared<Device>("cpu", "cpu");
  auto gpu = root.emplaceShared<Device>("gpu", "gpu");
  root.focus<Device>(cpu.ref());
  auto slot = root.addSlot<Renderer>("renderer");
  slot.select("Hardware");

  const ExportId deviceParam = nodes.exports.find(fixture.root, "device");
  const ExportId rendererParam = nodes.exports.find(fixture.root, "renderer");
  REQUIRE(deviceParam != InvalidExportId);
  REQUIRE(rendererParam != InvalidExportId);

  std::vector<MutationEvent> events;
  const uint64_t token = nodes.mutations.observe(
      [&](const MutationEvent &ev) { events.push_back(ev); });

  REQUIRE(nodes.exports.set(deviceParam, Value{"gpu"}));
  REQUIRE(events.size() == 1);
  const auto &focusMut = std::get<ParamMutation>(events.back());
  REQUIRE(focusMut.id == deviceParam);
  REQUIRE(focusMut.before.value.get<std::string>() == "cpu");
  REQUIRE(focusMut.after.value.get<std::string>() == "gpu");

  events.clear();
  REQUIRE(nodes.exports.set(rendererParam, Value{"Software"}));
  nodes.ops.maintain();
  REQUIRE(events.size() == 1);
  const auto &slotMut = std::get<ParamMutation>(events.back());
  REQUIRE(slotMut.id == rendererParam);
  REQUIRE(slotMut.before.value.get<std::string>() == "Hardware");
  REQUIRE(slotMut.after.value.get<std::string>() == "Software");

  nodes.mutations.unobserve(token);
}

TEST(Mutations_TreeMove, RuntimeFixture,
     "Builder::move фиксирует перестановку внутри родителя и перенос между "
     "ветками с точным oldBefore/newBefore.") {
  auto &nodes = fixture.run_ctx.nodes;
  const NodeId g1 = nodes.factory.folder(fixture.root, "g1");
  const NodeId g2 = nodes.factory.folder(fixture.root, "g2");
  const NodeId a = nodes.factory.folder(g1, "a");
  const NodeId b = nodes.factory.folder(g1, "b");
  const NodeId c = nodes.factory.folder(g1, "c");

  std::vector<MutationEvent> events;
  const uint64_t token = nodes.mutations.observe(
      [&](const MutationEvent &ev) { events.push_back(ev); });

  // Reorder within g1: move 'a' to the end (g1 children: a, b, c -> b, c, a)
  nodes.builder.move(a, g1, InvalidNodeId);
  REQUIRE(events.size() == 1);
  const auto &m1 = std::get<TreeMoveMutation>(events.back());
  REQUIRE(m1.node == a && m1.oldParent == g1 && m1.oldBefore == b &&
          m1.newParent == g1 && m1.newBefore == InvalidNodeId);

  // Move 'c' before 'b' (b, c, a -> c, b, a)
  events.clear();
  nodes.builder.move(c, g1, b);
  REQUIRE(events.size() == 1);
  const auto &m2 = std::get<TreeMoveMutation>(events.back());
  REQUIRE(m2.node == c && m2.oldParent == g1 && m2.oldBefore == a &&
          m2.newParent == g1 && m2.newBefore == b);

  // Move 'b' across parents to g2 (c, b, a -> c, a; g2: b)
  events.clear();
  nodes.builder.move(b, g2, InvalidNodeId);
  REQUIRE(events.size() == 1);
  const auto &m3 = std::get<TreeMoveMutation>(events.back());
  REQUIRE(m3.node == b && m3.oldParent == g1 && m3.oldBefore == a &&
          m3.newParent == g2 && m3.newBefore == InvalidNodeId);

  nodes.mutations.unobserve(token);
}

TEST(Mutations_GroupsSuppressCustomAndUnobserve, RuntimeFixture,
     "GroupScope, SuppressScope, record(CustomMutation) и отписка из "
     "обработчика работают корректно.") {
  auto &nodes = fixture.run_ctx.nodes;
  ParamsObject obj;
  auto root = fixture.build(fixture.root);
  const ExportId dt = root.param("dt", obj.dt);
  auto view = root.mutations();
  REQUIRE(view.exists() && !view.recording());

  std::vector<MutationEvent> events;
  uint64_t token = 0;
  token = nodes.mutations.observe([&](const MutationEvent &ev) {
    events.push_back(ev);
    if (std::holds_alternative<CustomMutation>(ev))
      nodes.mutations.unobserve(token);
  });
  REQUIRE(view.recording());

  {
    auto suppress = view.suppress();
    REQUIRE(!view.recording());
    REQUIRE(nodes.exports.set(dt, Value{0.9}));
    REQUIRE(events.empty());
  }
  REQUIRE(view.recording());

  {
    auto grp = view.group("edit", "param", "k1");
    REQUIRE(nodes.exports.set(dt, Value{0.2}));
    grp.cancel();
  }
  REQUIRE(events.size() == 3);
  REQUIRE(std::holds_alternative<GroupBegin>(events[0]));
  REQUIRE(std::holds_alternative<ParamMutation>(events[1]));
  REQUIRE(std::holds_alternative<GroupCancel>(events[2]));

  events.clear();
  view.record(CustomMutation{
      .owner = fixture.root,
      .generation = nodes.registry.generation(fixture.root),
      .category = "atoms",
      .label = "addAtom",
      .undo = [] { return true; },
      .redo = [] { return true; },
  });
  REQUIRE(events.size() == 1);
  REQUIRE(!view.recording()); // unobserved inside callback
  REQUIRE(nodes.exports.set(dt, Value{0.3}));
  REQUIRE(events.size() == 1);
}

} // namespace Lattice
