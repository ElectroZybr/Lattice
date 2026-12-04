#include <algorithm>
#include <iterator>
#include <optional>
#include <utility>

#include <Lattice/kernel/Blueprints.hpp>
#include <Lattice/kernel/Builder.hpp>
#include <Lattice/kernel/NodeSystem.hpp>
#include <Lattice/kernel/NodeViews.hpp>
#include <lattice-tools/Exception.hpp>

namespace Lattice {

Builder::Batch::Batch(Batch &&other) noexcept
    : builder_(std::exchange(other.builder_, nullptr)),
      branches_(std::move(other.branches_)),
      finished_(std::exchange(other.finished_, true)) {}

Builder::Batch::~Batch() { rollback(); }

NodeId Builder::Batch::add(NodeId parent, BlueprintId blueprint,
                           std::string_view instance) {
  if (!builder_ || finished_)
    throw Exception<Builder>("Cannot add a branch to a finished batch");

  NodeId branch = InvalidNodeId;
  try {
    branch = builder_->create(parent, blueprint, instance);
    branches_.push_back(branch);
    return branch;
  } catch (...) {
    if (branch != InvalidNodeId) {
      try {
        builder_->nodeSystem_.ops.destroyBranch(branch);
      } catch (...) {
        // Preserve the exception that interrupted add().
      }
    }
    rollback();
    throw;
  }
}

void Builder::Batch::commit() {
  if (!builder_ || finished_)
    throw Exception<Builder>("Cannot commit a finished batch");

  // Branches are complete once composed; commit only keeps them. A slot with
  // one implementation is filled now: the system is built, that is its first
  // need.
  finished_ = true;
  builder_->nodeSystem_.choices.fill();
  builder_->nodeSystem_.ops.reportBuilds();
}

void Builder::Batch::rollback() noexcept {
  if (!builder_ || finished_)
    return;

  for (auto it = branches_.rbegin(); it != branches_.rend(); ++it) {
    try {
      builder_->nodeSystem_.ops.destroyBranch(*it);
    } catch (...) {
      // Rollback must remain safe during stack unwinding.
    }
  }

  branches_.clear();
  finished_ = true;
}

NodeId Builder::add(NodeId parent, BlueprintId blueprint,
                    std::string_view instance) {
  Batch batch = begin();
  const NodeId branch = batch.add(parent, blueprint, instance);
  batch.commit();
  return branch;
}

void Builder::move(NodeId id, NodeId newParent) {
  const auto before =
      nodeSystem_.registry.require(id).parent == newParent ? id : InvalidNodeId;
  move(id, newParent, before);
}

void Builder::move(NodeId id, NodeId newParent, NodeId before) {
  auto &registry = nodeSystem_.registry;
  const auto &node = registry.require(id);
  const auto oldParent = node.parent;
  const auto &destination = registry.require(newParent);
  if (oldParent == InvalidNodeId || node.state != NodeState::Active ||
      destination.state != NodeState::Active || nodeSystem_.ops.composing())
    throw Exception<Builder>(
        "Cannot move node #{} under node #{} in its current state", id,
        newParent);
  if (before != InvalidNodeId && registry.require(before).parent != newParent)
    throw Exception<Builder>("Node #{} is not a child of node #{}", before,
                             newParent);
  const auto captureMove = [&]() -> std::optional<TreeMoveMutation> {
    if (!nodeSystem_.mutations.recording())
      return std::nullopt;
    const auto children = registry.children(oldParent);
    const auto pos = std::ranges::find(children, id);
    const NodeId oldBefore =
        (pos != children.end() && std::next(pos) != children.end())
            ? *std::next(pos)
            : InvalidNodeId;
    const auto gen = [&](NodeId target) {
      return target != InvalidNodeId ? registry.generation(target) : 0;
    };
    return TreeMoveMutation{
        .node = id,
        .generation = registry.generation(id),
        .oldParent = oldParent,
        .oldParentGeneration = registry.generation(oldParent),
        .oldBefore = oldBefore,
        .oldBeforeGeneration = gen(oldBefore),
        .newParent = newParent,
        .newParentGeneration = registry.generation(newParent),
        .newBefore = before,
        .newBeforeGeneration = gen(before),
    };
  };
  if (oldParent == newParent) {
    if (before == id)
      return;
    const auto children = registry.children(oldParent);
    const auto target = before == InvalidNodeId
                            ? children.end()
                            : std::ranges::find(children, before);
    if (std::next(std::ranges::find(children, id)) == target)
      return;
    auto recorded = captureMove();
    registry.move(id, newParent, before);
    nodeSystem_.ops.invalidate(newParent);
    if (recorded)
      nodeSystem_.mutations.emit(*recorded);
    return;
  }
  if (node.kind == NodeKind::Slot || node.kind == NodeKind::Binding ||
      nodeSystem_.ops.root(id) != nodeSystem_.ops.root(newParent) ||
      nodeSystem_.ops.isUnder(newParent, id))
    throw Exception<Builder>("Cannot move node #{} under node #{}", id,
                             newParent);
  if (registry.find(node.name, newParent, node.bp) != InvalidNodeId)
    throw Exception<Builder>("Node '{}' already exists under node #{}",
                             node.name, newParent);

  auto &context = nodeSystem_.context;
  if (const auto *scope = context.scope(context.findScope(oldParent)))
    for (const auto &entry : scope->roles)
      if (entry.target == id ||
          std::ranges::find(entry.candidates, id) != entry.candidates.end())
        throw Exception<Builder>(
            "Node #{} is selected through its parent's Context", id);
  if (node.kind == NodeKind::Object && node.bp != InvalidBlueprintId) {
    if (const auto *scope = context.scope(context.findScope(newParent)))
      for (const auto &collection : scope->collected)
        if (nodeSystem_.blueprints.isA(node.bp, collection.api))
          throw Exception<Builder>(
              "Node #{} would enter a parent-owned Context collection", id);
    if (!node.chosen())
      for (const auto sibling : registry.children(newParent)) {
        const auto &other = registry.require(sibling);
        if (other.bp == node.bp && !other.chosen())
          throw Exception<Builder>(
              "Node #{} would change a parent-owned choice", id);
      }
  }

  auto recorded = captureMove();
  const auto affected = nodeSystem_.ops.collectTree(id);
  registry.move(id, newParent, before);
  nodeSystem_.ops.invalidate(oldParent);
  for (const auto changed : affected)
    nodeSystem_.ops.invalidate(changed);
  if (recorded)
    nodeSystem_.mutations.emit(*recorded);
}

void Builder::del(NodeId parent, NodeId child) {
  const auto &owner = nodeSystem_.registry.require(parent);
  const auto &target = nodeSystem_.registry.require(child);

  if (owner.state == NodeState::Retiring)
    throw Exception<Builder>("Cannot delete a child of retiring node #{}",
                             parent);

  if (target.parent != parent)
    throw Exception<Builder>("Node #{} is not a direct child of node #{}",
                             child, parent);

  if (target.state == NodeState::Retiring)
    throw Exception<Builder>("Node #{} is already retiring", child);

  nodeSystem_.ops.retireBranch(child);
}

::NodeBuild Builder::node(NodeId id) {
  nodeSystem_.registry.require(id);
  return ::NodeBuild{id, nodeSystem_};
}

NodeId Builder::create(NodeId parent, BlueprintId blueprint,
                       std::string_view instance) {
  if (parent != InvalidNodeId)
    nodeSystem_.registry.require(parent);
  nodeSystem_.blueprints.require(blueprint);

  const BlueprintId type = nodeSystem_.factory.typeOf(
      nodeSystem_.blueprints.resolveImplementation(blueprint));
  if (nodeSystem_.registry.find(instance, parent, type) != InvalidNodeId)
    throw Exception<Builder>("Branch '{}:{}' already exists under node #{}",
                             nodeSystem_.blueprints.require(type).shortName(),
                             instance, parent);

  return nodeSystem_.factory.component(parent, blueprint, instance);
}

} // namespace Lattice
