#include <stdexcept>

#include <Lattice/Lattice.hpp>
#include <Lattice/tests/RuntimeFixture.hpp>
#include <initializer_list>
#include <lattice-test/Tests.hpp>

namespace Lattice {
namespace {

struct BuilderTestObject {
    inline static int constructed = 0;
    BuilderTestObject() { ++constructed; }
};

void composeObject(::NodeBuild root) {
    root.emplace<BuilderTestObject>("object");
}

void composeFailing(::NodeBuild root) {
    root.emplace<BuilderTestObject>("partial");
    throw std::runtime_error("compose failed");
}

bool failOnce = true;

void composeFailingOnce(::NodeBuild root) {
    root.emplace<BuilderTestObject>("partial");
    if (failOnce) {
        failOnce = false;
        throw std::runtime_error("compose failed");
    }
}

}

TEST(Builder_BuildsBranch, RuntimeFixture,
    "Builder должен собрать ветку композиции.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderBranch", composeObject);

    const NodeId branch = nodes.builder.add(fixture.root, blueprint, "one");

    REQUIRE(branch != InvalidNodeId);
    REQUIRE(fixture.build(branch).find<BuilderTestObject>("object").exists());
}

TEST(Builder_MovesBranchInPlace, RuntimeFixture,
    "Перенос сохраняет объект, поколение, экспорты и дочерние узлы.") {
    auto& nodes = fixture.run_ctx.nodes;
    const auto left = nodes.factory.folder(fixture.root, "left");
    const auto right = nodes.factory.folder(fixture.root, "right");
    const auto type = nodes.blueprints.addComposition("BuilderMovable", composeObject);
    const auto branch = nodes.builder.add(left, type, "panel");
    const auto child = fixture.build(branch).find<BuilderTestObject>("object");
    const auto generation = nodes.registry.generation(branch);
    const auto* object = child.get();
    int setting = 17;
    const auto param = nodes.exports.param(branch, "setting", setting);
    nodes.builder.move(branch, right);
    REQUIRE(nodes.registry.find("panel", right, type) == branch);
    REQUIRE(nodes.registry.find("panel", left, type) == InvalidNodeId);
    REQUIRE(nodes.registry.generation(branch) == generation);
    REQUIRE(fixture.build(branch).find<BuilderTestObject>("object").get() == object);
    REQUIRE(nodes.exports.find(branch, "setting") == param);
    REQUIRE(nodes.exports.value(param).get<int64_t>() == 17);

    const auto obstacle = nodes.builder.add(left, type, "panel");
    bool rejected = false;
    try {
        nodes.builder.move(branch, left);
    } catch (const std::exception&) {
        rejected = true;
    }
    REQUIRE(rejected);
    REQUIRE(nodes.registry.find("panel", left, type) == obstacle);
    REQUIRE(nodes.registry.require(branch).parent == right);

    rejected = false;
    try {
        nodes.builder.move(right, branch);
    } catch (const std::exception&) {
        rejected = true;
    }
    REQUIRE(rejected);
    nodes.builder.del(fixture.root, left);
    nodes.ops.maintain();
    REQUIRE(nodes.registry.find("panel", right, type) == branch);
}

TEST(Builder_ReordersChildrenInPlace, RuntimeFixture,
     "Позиция при переносе меняет порядок детей с сохранением их "
     "идентичности.") {
    auto& nodes = fixture.run_ctx.nodes;
    const auto source = nodes.factory.folder(fixture.root, "source");
    const auto group = nodes.factory.folder(fixture.root, "group");
    const auto first = nodes.factory.folder(group, "first");
    const auto second = nodes.factory.folder(group, "second");
    const auto incoming = nodes.factory.folder(source, "incoming");
    const auto generation = nodes.registry.generation(second);
    const auto orderIs = [&](std::initializer_list<NodeId> expected) {
        return std::ranges::equal(nodes.registry.children(group), expected);
    };

    nodes.builder.move(second, group, first);
    CHECK(orderIs({second, first}));
    CHECK(nodes.registry.generation(second) == generation);
    CHECK(nodes.registry.find("second", group) == second);

    nodes.builder.move(incoming, group, first);
    CHECK(orderIs({second, incoming, first}));
    nodes.builder.move(second, group, InvalidNodeId);
    CHECK(orderIs({incoming, first, second}));

    bool rejected = false;
    try {
        nodes.builder.move(second, group, source);
    } catch (const std::exception&) {
        rejected = true;
    }
    CHECK(rejected);
    CHECK(orderIs({incoming, first, second}));
}

TEST(Builder_BuildsRoot, RuntimeFixture,
    "Builder должен уметь собрать корневую ветку без особого пути.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderRoot", composeObject);

    const NodeId root = nodes.builder.add(InvalidNodeId, blueprint);

    REQUIRE(nodes.registry.require(root).parent == InvalidNodeId);
    REQUIRE(fixture.build(root).find<BuilderTestObject>("object").exists());

    nodes.ops.destroyBranch(root);
}

TEST(Builder_BatchBuildsSeveralBranches, RuntimeFixture,
    "Batch должен собрать все ветки и сохранить их после commit.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderBatch", composeObject);
    BuilderTestObject::constructed = 0;

    auto batch = nodes.builder.begin();
    const NodeId one = batch.add(fixture.root, blueprint, "one");
    const NodeId two = batch.add(fixture.root, blueprint, "two");
    batch.commit();

    REQUIRE(BuilderTestObject::constructed == 2);
    REQUIRE(nodes.registry.get(one) != nullptr);
    REQUIRE(nodes.registry.get(two) != nullptr);
}

TEST(Builder_ComposeFailureRollsBackBatch, RuntimeFixture,
    "Ошибка композиции должна удалить все ветки текущего batch.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId regular = nodes.blueprints.addComposition("BuilderRollbackRegular", composeObject);
    const BlueprintId failing = nodes.blueprints.addComposition("BuilderRollbackFailing", composeFailing);

    bool thrown = false;
    try {
        auto batch = nodes.builder.begin();
        batch.add(fixture.root, regular, "regular");
        batch.add(fixture.root, failing, "failing");
        batch.commit();
    } catch (const std::runtime_error&) {
        thrown = true;
    }

    REQUIRE(thrown);
    REQUIRE(nodes.registry.find("regular", fixture.root, regular) == InvalidNodeId);
    REQUIRE(nodes.registry.find("failing", fixture.root, failing) == InvalidNodeId);
    REQUIRE(nodes.registry.children(fixture.root).empty());
}

TEST(Builder_RejectsExistingBranch, RuntimeFixture,
    "Builder не должен принимать существующую ветку за созданную транзакцией.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderDuplicate", composeObject);
    nodes.builder.add(fixture.root, blueprint, "same");

    bool thrown = false;
    try {
        nodes.builder.add(fixture.root, blueprint, "same");
    } catch (const ExceptionBase&) {
        thrown = true;
    }

    REQUIRE(thrown);
    REQUIRE(nodes.registry.find("same", fixture.root, blueprint) != InvalidNodeId);
}

TEST(Builder_UncommittedBatchRollsBack, RuntimeFixture,
    "Незавершённый batch должен откатываться при выходе из scope.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderUncommitted", composeObject);

    {
        auto batch = nodes.builder.begin();
        batch.add(fixture.root, blueprint, "temporary");
    }

    REQUIRE(nodes.registry.find("temporary", fixture.root, blueprint) == InvalidNodeId);
}

TEST(Builder_DelRetiresDirectChild, RuntimeFixture,
    "Builder::del должен завершить непосредственного ребёнка; удаление — после maintain.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderDel", composeObject);
    const NodeId branch = nodes.builder.add(fixture.root, blueprint, "branch");

    nodes.builder.del(fixture.root, branch);

    REQUIRE(nodes.registry.require(branch).state == NodeState::Retiring);
    nodes.ops.maintain();
    REQUIRE(nodes.registry.get(branch) == nullptr);
}

TEST(Builder_DelRejectsNonDirectChild, RuntimeFixture,
    "Builder::del должен принимать только непосредственного ребёнка указанного owner.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderDelParent", composeObject);
    const NodeId parent = nodes.builder.add(fixture.root, blueprint, "parent");
    const NodeId child = nodes.registry.find("object", parent, nodes.blueprints.id<BuilderTestObject>());

    bool thrown = false;
    try {
        nodes.builder.del(fixture.root, child);
    } catch (const ExceptionBase&) {
        thrown = true;
    }

    REQUIRE(thrown);
    REQUIRE(nodes.registry.get(child) != nullptr);
    REQUIRE(nodes.registry.require(child).state == NodeState::Active);
}

TEST(Builder_ComposeFailureLeavesNoRegistryGarbageAndCanRetry, RuntimeFixture,
    "Ошибка композиции должна полностью откатить ветку и освободить её имя для повторного add.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderRetry", composeFailingOnce);
    failOnce = true;
    const size_t childrenBefore = nodes.registry.children(fixture.root).size();

    bool thrown = false;
    try {
        nodes.builder.add(fixture.root, blueprint, "retry");
    } catch (const std::runtime_error&) {
        thrown = true;
    }

    REQUIRE(thrown);
    REQUIRE(nodes.registry.children(fixture.root).size() == childrenBefore);
    REQUIRE(nodes.registry.find("retry", fixture.root, blueprint) == InvalidNodeId);

    const NodeId child = nodes.builder.add(fixture.root, blueprint, "retry");

    REQUIRE(child != InvalidNodeId);
    REQUIRE(nodes.registry.find("retry", fixture.root, blueprint) == child);
    REQUIRE(nodes.registry.children(fixture.root).size() == childrenBefore + 1);
}

TEST(Builder_ReportsNewNodes, RuntimeFixture,
    "После сборки наблюдатели узнают о новых узлах; сборка внутри наблюдателя сообщается после него, отписанный не вызывается.") {
    auto& nodes = fixture.run_ctx.nodes;
    const BlueprintId blueprint = nodes.blueprints.addComposition("BuilderReported", composeObject);
    nodes.ops.reportBuilds(); // the fixture's own nodes are not news
    int reports = 0;
    bool nested = false;
    const auto token = nodes.ops.observeBuilds([&] {
        ++reports;
        if (!nested) {
            nested = true;
            nodes.builder.add(fixture.root, blueprint, "nested");
        }
    });

    nodes.builder.add(fixture.root, blueprint, "first");
    REQUIRE(reports == 2, "the build and the build made inside the observer");
    nodes.ops.maintain();
    REQUIRE(reports == 2, "nothing new: no report");

    // A new export without a new node (a slot's replaced implementation) is news too.
    struct Value { double v = 0; } value;
    fixture.build(fixture.root).param("reported", value.v);
    nodes.ops.reportBuilds();
    REQUIRE(reports == 3, "a new export is reported");

    nodes.ops.unobserveBuilds(token);
    nodes.builder.add(fixture.root, blueprint, "second");
    REQUIRE(reports == 3);
}

}
