#include <algorithm>
#include <string>
#include <vector>

#include <Lattice/Composition.hpp>
#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

namespace Lattice::CollectionTests {
namespace {

struct ItemAPI {
  virtual ~ItemAPI() = default;
  virtual std::string label() const = 0;
};

struct AlphaItem final : ItemAPI {
  explicit AlphaItem(std::string tag = "a") : tag_(std::move(tag)) {}
  std::string label() const override { return "alpha:" + tag_; }
  std::string tag_;
};

struct BetaItem final : ItemAPI {
  std::string label() const override { return "beta"; }
};

auto composeAlpha(NodeBuild &node) {
  auto item = node.construct<AlphaItem, ItemAPI>("default");
  item.param("tag", &AlphaItem::tag_);
  return item;
}

auto composeBeta(NodeBuild &node) {
  return node.construct<BetaItem, ItemAPI>();
}

struct PlainEntry {
  int value = 42;
};

void composePlain(NodeBuild node) {
  auto entry = node.construct<PlainEntry>();
  entry.param("value", &PlainEntry::value);
}

struct Manager {
  std::vector<ItemAPI *> items;
  ItemAPI *focused = nullptr;
};

Collection<ItemAPI> cfgHolder;

} // namespace

TEST(Collection_SingleImplementationAndRemove, RuntimeFixture,
     "Collection::add с одной реализацией выбирает её автоматически и удаляет "
     "только своих активных детей.") {
  auto &nodes = fixture.run_ctx.nodes;
  fixture.run_ctx.blueprints.addImplementation(
      implementation<ItemAPI, composeAlpha>("CollectionSingle::Alpha"));

  auto root = fixture.build(fixture.root);
  auto items = root.addCollection<ItemAPI>("items");
  REQUIRE(items.valid());
  REQUIRE(items.implementations() == std::vector<std::string>{"Alpha"});

  const NodeId first = items.add("first");
  const NodeId second = items.add("second", "Alpha");
  REQUIRE(first != InvalidNodeId);
  REQUIRE(second != InvalidNodeId);
  REQUIRE(items.contains("first"));
  REQUIRE(items.contains("second"));
  REQUIRE((items.names() == std::vector<std::string>{"first", "second"}));

  auto ref = items.find("first");
  REQUIRE(ref);
  REQUIRE(ref->label() == "alpha:default");
  REQUIRE(!items.find("missing"));

  const NodeId foreign = root.emplace<PlainEntry>("foreign").id();
  REQUIRE(!items.remove(foreign));
  REQUIRE(!items.remove("foreign"));
  REQUIRE(nodes.registry.get(foreign) != nullptr);

  REQUIRE(items.remove("first"));
  REQUIRE(items.remove(second));
  REQUIRE(!items.remove("first"));
  nodes.ops.maintain();
  REQUIRE(!items.contains("first"));
  REQUIRE(!items.contains("second"));
}

TEST(Collection_MultipleImplementationsRequireName, RuntimeFixture,
     "Collection::add при нескольких реализациях без имени бросает ошибку со "
     "списком кандидатов и выбирает явно по имени.") {
  auto &nodes = fixture.run_ctx.nodes;
  fixture.run_ctx.blueprints.addImplementation(
      implementation<ItemAPI, composeAlpha>("CollectionMulti::Alpha"));
  fixture.run_ctx.blueprints.addImplementation(
      implementation<ItemAPI, composeBeta>("CollectionMulti::Beta"));

  auto root = fixture.build(fixture.root);
  auto items = root.collection<ItemAPI>();
  REQUIRE(items.implementations() ==
          (std::vector<std::string>{"Alpha", "Beta"}));

  bool threw = false;
  try {
    items.add("one");
  } catch (const ExceptionBase &error) {
    threw = true;
    const std::string msg = error.what();
    REQUIRE(msg.find("Alpha") != std::string::npos);
    REQUIRE(msg.find("Beta") != std::string::npos);
  }
  REQUIRE(threw);

  bool unknownThrew = false;
  try {
    items.add("one", "Gamma");
  } catch (const ExceptionBase &error) {
    unknownThrew = true;
    const std::string msg = error.what();
    REQUIRE(msg.find("Alpha") != std::string::npos);
    REQUIRE(msg.find("Beta") != std::string::npos);
  }
  REQUIRE(unknownThrew);

  const NodeId a = items.add("one", "Alpha");
  const NodeId b = items.add("two", "CollectionMulti::Beta");
  REQUIRE(nodes.registry.get(a));
  REQUIRE(nodes.registry.get(b));
  REQUIRE(items.find("one")->label() == "alpha:default");
  REQUIRE(items.find("two")->label() == "beta");
}

TEST(Collection_SelfComposableBlueprint, RuntimeFixture,
     "Collection работает и для composable-типа без отдельных реализаций.") {
  fixture.run_ctx.blueprints.addComposition(typeKey<PlainEntry>(),
                                            composePlain);
  auto root = fixture.build(fixture.root);
  auto entries = root.addCollection<PlainEntry>("entries");
  const NodeId id = entries.add("p1");
  REQUIRE(id != InvalidNodeId);
  REQUIRE(entries.find("p1"));
  REQUIRE(entries.find("p1")->value == 42);
}

TEST(Collection_WithCandidatesFocusAndConfigure, RuntimeFixture,
     "Collection вместе с candidates<API>() и configure обновляет набор и "
     "фокус при добавлении и удалении.") {
  auto &nodes = fixture.run_ctx.nodes;
  fixture.run_ctx.blueprints.addImplementation(
      implementation<ItemAPI, composeAlpha>("CollectionCfg::Alpha"));
  fixture.run_ctx.blueprints.addImplementation(
      implementation<ItemAPI, composeBeta>("CollectionCfg::Beta"));

  cfgHolder = {};
  const BlueprintId bp = fixture.run_ctx.blueprints.addComposition(
      "CollectionCfgBranch",
      [](NodeBuild branch) {
        branch.candidates<ItemAPI>();
        branch.focus<ItemAPI>();
        cfgHolder = branch.collection<ItemAPI>();
        branch.construct<Manager>();
      },
      [](NodeConfigure branch) {
        auto *mgr = branch.self<Manager>();
        mgr->items = branch.candidates<ItemAPI>();
        try {
          mgr->focused = branch.focus<ItemAPI>();
        } catch (const ExceptionBase &) {
          mgr->focused = nullptr;
        }
      });

  const NodeId branchId = nodes.builder.add(fixture.root, bp, "mgr");
  auto *mgr =
      static_cast<Manager *>(nodes.registry.require(branchId).object.ptr);
  REQUIRE(mgr->items.empty());
  REQUIRE(mgr->focused == nullptr);

  cfgHolder.add("first", "Alpha");
  nodes.ops.maintain();
  REQUIRE(mgr->items.size() == 1);
  REQUIRE(mgr->focused != nullptr);
  REQUIRE(mgr->focused->label() == "alpha:default");

  cfgHolder.add("second", "Beta");
  nodes.ops.maintain();
  REQUIRE(mgr->items.size() == 2);
  // First candidate was pinned on first use.
  REQUIRE(mgr->focused != nullptr);
  REQUIRE(mgr->focused->label() == "alpha:default");

  REQUIRE(cfgHolder.remove("first"));
  nodes.ops.maintain();
  REQUIRE(mgr->items.size() == 1);
  REQUIRE(mgr->focused != nullptr);
  REQUIRE(mgr->focused->label() == "beta");
}

} // namespace Lattice::CollectionTests
