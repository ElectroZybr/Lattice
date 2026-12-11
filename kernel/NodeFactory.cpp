#include "Lattice/kernel/Blueprints.hpp"
#include "Lattice/kernel/Consts.hpp"
#include <Lattice/kernel/Node.hpp>
#include <Lattice/kernel/NodeContext.hpp>
#include <Lattice/kernel/NodeFactory.hpp>
#include <Lattice/kernel/NodeOps.hpp>
#include <Lattice/kernel/NodeRegistry.hpp>
#include <Lattice/kernel/NodeSystem.hpp>
#include <Lattice/kernel/NodeViews.hpp>
#include <format>
#include <lattice-messages/Messages.hpp>
#include <ranges>
#include <string>

namespace Lattice {

namespace {
constexpr uint64_t NormalIdentity = std::numeric_limits<uint64_t>::max();
}

NodeId NodeFactory::createNode(NodeId parent, std::string_view name,
                               BlueprintId bp, NodeKind kind,
                               uint64_t discriminator, bool candidate) {
  NodeId previous = InvalidNodeId;

  if (parent != InvalidNodeId &&
      nodeSystem_.registry.require(parent).state == NodeState::Retiring)
    throw Exception<NodeFactory>(
        "Cannot create a node under retiring parent #{}", parent);

  // Siblings of one type are candidates of a choice; parts built from an
  // implementation (lights of a scene) are plain children, they and their
  // choice stay out of it.
  if (candidate && kind == NodeKind::Object &&
      discriminator == NormalIdentity && parent != InvalidNodeId &&
      bp != InvalidBlueprintId) {
    for (NodeId child : nodeSystem_.registry.children(parent)) {
      const auto &sibling = nodeSystem_.registry.require(child);
      if (sibling.bp == bp && !(sibling.kind == NodeKind::Object &&
                                sibling.choice != InvalidBlueprintId)) {
        previous = child;
        break;
      }
    }
  }

  Node node{
      .name = std::string(name), .parent = parent, .bp = bp, .kind = kind};

  const NodeId id = nodeSystem_.registry.create(std::move(node), discriminator);

  if (previous != InvalidNodeId) {
    const RoleId role =
        nodeSystem_.context.role(nodeSystem_.blueprints.require(bp).name);
    const ContextScopeId scope = nodeSystem_.context.createScope(parent);

    nodeSystem_.context.addCandidate(scope, role, previous);
    nodeSystem_.context.addCandidate(scope, role, id);
    nodeSystem_.choices.offer(scope, role);
  }

  // A branch that collects a role makes every such child its candidate, parts
  // too.
  if (kind == NodeKind::Object && parent != InvalidNodeId &&
      bp != InvalidBlueprintId)
    if (const ContextScopeId scope = nodeSystem_.context.findScope(parent);
        scope != InvalidContextScopeId) {
      const auto collected = nodeSystem_.context.scope(scope)->collected;
      for (const auto &item : collected)
        if (nodeSystem_.blueprints.isA(bp, item.api)) {
          nodeSystem_.context.addCandidate(scope, item.role, id);
          nodeSystem_.choices.offer(scope, item.role);
        }
    }

  std::string label;

  if (bp != InvalidBlueprintId)
    label += nodeSystem_.blueprints.require(bp).name;
  if (!name.empty())
    label += std::format(":{}", name);

  Message::info("NodeFactory", "added node '{}'", label);

  if (parent != InvalidNodeId)
    nodeSystem_.ops.invalidate(parent);
  return id;
}

NodeId NodeFactory::emplace(NodeId parent, BlueprintId type,
                            std::string_view instance,
                            void (*construct)(void *, NodeId, void *),
                            void *arguments, const BlueprintOps *ops,
                            bool candidate) {
  const auto meta = nodeSystem_.blueprints.require(type).meta;
  if (!meta.allocate || !(ops ? ops : meta.ops) || !construct)
    throw Exception<NodeFactory>("Blueprint has no object storage operations");
  if (nodeSystem_.registry.find(instance, parent, type) != InvalidNodeId)
    throw Exception<NodeFactory>("Object '{}' already exists under node #{}",
                                 instance, parent);

  const NodeId id = createNode(parent, instance, type, NodeKind::Object,
                               NormalIdentity, candidate);
  this->construct(id, type, construct, arguments, ops);
  return id;
}

void NodeFactory::construct(NodeId id, BlueprintId type,
                            void (*constructor)(void *, NodeId, void *),
                            void *arguments, const BlueprintOps *ops) {
  const auto meta = nodeSystem_.blueprints.require(type).meta;
  const BlueprintOps *destroyOps = ops ? ops : meta.ops;
  if (!meta.allocate || !destroyOps || !constructor)
    throw Exception<NodeFactory>("Blueprint has no object storage operations");
  {
    auto &node = nodeSystem_.registry.require(id);
    // A slot (or a child built from an implementation) being composed holds the
    // implementation object itself.
    const bool slot =
        (node.kind == NodeKind::Slot || node.kind == NodeKind::Object) &&
        node.object.building && !node.object.ptr;
    const bool holder =
        node.kind == NodeKind::Object || node.kind == NodeKind::Folder;
    if (node.state != NodeState::Active || node.object.ptr ||
        (!slot && (!holder || node.object.building)))
      throw Exception<NodeFactory>("Node #{} cannot hold another object", id);
    // A structural branch becomes the node of its object; its children stay
    // owned by it.
    if (!slot)
      node.kind = NodeKind::Object;
  }
  try {
    void *storage = meta.allocate();
    nodeSystem_.ops.bindObjectOps(id, destroyOps);
    nodeSystem_.registry.require(id).object = {
        .ptr = storage, .bp = type, .building = true, .constructed = false};
    constructor(storage, id, arguments);
    auto &object = nodeSystem_.registry.require(id).object;
    object.constructed = true;
    object.building = false;
    nodeSystem_.ops.invalidate(id);
  } catch (...) {
    nodeSystem_.ops.destroyBranch(id);
    throw;
  }
}

NodeId NodeFactory::folder(NodeId parent, std::string_view name) {
  return createNode(parent, name, InvalidBlueprintId, NodeKind::Folder);
}

void NodeFactory::constructObject(NodeId id, BlueprintId implementation) {
  const auto blueprint = nodeSystem_.blueprints.require(implementation);

  // configure runs once the composition is complete, then again on tree
  // changes.
  struct Composing {
    NodeOps &ops;
    NodeId id;
    bool done = false;
    ~Composing() {
      if (!done)
        ops.abortCompose(id);
    }
  };

  if (blueprint.meta.composeSlot) {
    auto build = nodeSystem_.builder.node(id);
    nodeSystem_.registry.require(id).choice = implementation;
    nodeSystem_.registry.require(id).object.building = true;
    nodeSystem_.ops.beginCompose(id);
    Composing composing{nodeSystem_.ops, id};
    const auto target = blueprint.meta.composeSlot(build);
    // The implementation object lives on its node (slot.construct<Impl, API>):
    // a slot of the API, or a child built from the implementation itself.
    auto &node = nodeSystem_.registry.require(id);
    node.object.building = false;
    const BlueprintId api =
        node.kind == NodeKind::Slot || blueprint.bases.empty()
            ? node.bp
            : blueprint.bases.front();
    if (target != id || !node.object.ptr || !nodeSystem_.query.resolve(id, api))
      throw Exception<NodeFactory>(
          "Slot composition must construct its API object on the slot");
    composing.done = true;
    nodeSystem_.ops.endCompose(id);
    return;
  }

  if (blueprint.meta.compose) {
    nodeSystem_.registry.require(id).object.bp = implementation;
    const bool outermost = !nodeSystem_.ops.composing();
    nodeSystem_.ops.beginCompose(id);
    Composing composing{nodeSystem_.ops, id};
    try {
      blueprint.meta.compose(nodeSystem_.builder.node(id));
    } catch (const ChoiceRequired &required) {
      if (!outermost)
        throw;
      // The branch waits for the choice: its node stays, what it built goes.
      auto relative = required.owner == InvalidNodeId ||
                              !nodeSystem_.registry.get(required.owner)
                          ? std::string{}
                          : nodeSystem_.choices.relativeName(id, required.owner,
                                                             required.name);
      nodeSystem_.exports.remove(id);
      nodeSystem_.ops.clearContents(id);
      nodeSystem_.dependencies.clearDependencies(id);
      if (const auto scope = nodeSystem_.context.findScope(id);
          scope != InvalidContextScopeId)
        nodeSystem_.context.destroyScope(scope);
      nodeSystem_.choices.defer(id, implementation, required,
                                std::move(relative));
      return;
    }
    composing.done = true;
    nodeSystem_.ops.endCompose(id);
    return;
  }

  throw Exception<NodeFactory>("Blueprint '{}' is not composable",
                               blueprint.name);
}

void *NodeFactory::resolve(NodeId id, BlueprintId api) const {
  return nodeSystem_.query.resolve(id, api);
}

NodeId NodeFactory::component(NodeId parent, BlueprintId api,
                              std::string_view instance) {
  nodeSystem_.blueprints.require(api);

  const BlueprintId impl = nodeSystem_.blueprints.resolveImplementation(api);
  const BlueprintId type = typeOf(impl);
  const bool part = type != impl;

  if (const NodeId existing = nodeSystem_.registry.find(instance, parent, type);
      existing != InvalidNodeId) {
    const auto &node = nodeSystem_.registry.require(existing);

    if (node.state == NodeState::Retiring)
      throw Exception<NodeFactory>("Node #{} is retiring", existing);

    if (node.kind == NodeKind::Object &&
        (part ? node.choice == impl : node.bp == impl))
      return existing;

    throw Exception<NodeFactory>("Node '{}' already exists under parent #{}",
                                 instance, parent);
  }

  const NodeId id = createNode(parent, instance, type, NodeKind::Object,
                               NormalIdentity, !part);
  try {
    constructObject(id, impl);
  } catch (...) {
    nodeSystem_.ops.destroyBranch(id);

    throw;
  }

  return id;
}

BlueprintId NodeFactory::typeOf(BlueprintId blueprint) const {
  const auto &found = nodeSystem_.blueprints.require(blueprint);
  return found.meta.composeSlot && !found.bases.empty() ? found.bases.front()
                                                        : blueprint;
}

NodeId NodeFactory::component(NodeId parent, std::string_view blueprint,
                              std::string_view instance) {
  const BlueprintId id = nodeSystem_.blueprints.resolve(blueprint);
  if (id == InvalidBlueprintId)
    throw Exception<NodeFactory>("Unknown blueprint '{}'", blueprint);
  return component(parent, id, instance);
}

NodeId NodeFactory::slot(NodeId parent, std::string_view api,
                         std::string_view instance) {
  const BlueprintId id = nodeSystem_.blueprints.resolve(api);
  if (id == InvalidBlueprintId)
    throw Exception<NodeFactory>("Unknown API '{}'", api);
  return slot(parent, id, instance);
}

NodeId NodeFactory::slot(NodeId parent, BlueprintId api,
                         std::string_view instance) {
  nodeSystem_.blueprints.require(api);

  if (const NodeId existing = nodeSystem_.registry.find(instance, parent, api);
      existing != InvalidNodeId) {
    const auto &node = nodeSystem_.registry.require(existing);
    if (node.state == NodeState::Retiring)
      throw Exception<NodeFactory>("Node #{} is retiring", existing);
    if (node.kind == NodeKind::Slot && node.bp == api)
      return existing;
  }

  const NodeId id = createNode(parent, instance, api, NodeKind::Slot);

  const RoleId role =
      nodeSystem_.context.role(nodeSystem_.blueprints.require(api).name);
  const ContextScopeId scope = nodeSystem_.context.createScope(parent);

  nodeSystem_.context.addCandidate(scope, role, id);
  nodeSystem_.choices.offer(scope, role);
  nodeSystem_.choices.declareSlot(id);

  return id;
}

bool NodeFactory::choice(NodeId id, BlueprintId impl) {
  const BlueprintId api = nodeSystem_.registry.require(id).bp;
  const BlueprintId current = nodeSystem_.registry.require(id).choice;

  if (nodeSystem_.registry.require(id).state == NodeState::Retiring)
    throw Exception<NodeFactory>("Node #{} is retiring", id);

  if (nodeSystem_.registry.require(id).kind != NodeKind::Slot)
    throw Exception<NodeFactory>("Node #{} is not a slot", id);

  if (!nodeSystem_.blueprints.isA(impl, api))
    throw Exception<NodeFactory>("'{}' does not implement '{}'",
                                 nodeSystem_.blueprints.require(impl).name,
                                 nodeSystem_.blueprints.require(api).name);

  if (current == impl && !nodeSystem_.registry.require(id).object.building)
    return true;

  const auto blueprint = nodeSystem_.blueprints.require(impl);
  if (!blueprint.meta.compose && !blueprint.meta.composeSlot)
    throw Exception<NodeFactory>("Blueprint '{}' is not composable",
                                 nodeSystem_.blueprints.require(impl).name);

  const auto subtree = nodeSystem_.ops.collectTree(id);
  const auto inSlotSubtree = [&](NodeId candidate) {
    return candidate == id ||
           std::ranges::find(subtree, candidate) != subtree.end();
  };
  const auto collectExternalDependents = [&]() {
    std::vector<NodeId> result;
    const auto addFrom = [&](NodeId target) {
      for (NodeId dep : nodeSystem_.dependencies.dependents(target))
        if (!inSlotSubtree(dep) &&
            std::ranges::find(result, dep) == result.end())
          result.push_back(dep);
    };
    addFrom(id);
    for (NodeId child : subtree)
      addFrom(child);
    return result;
  };

  // Composed slots have no object at the slot node: retire their owned subtree
  // through the normal lifecycle, keeping the slot identity/context candidate
  // alive.
  const auto currentBlueprint = nodeSystem_.blueprints.get(current);
  if (currentBlueprint && currentBlueprint->meta.composeSlot) {
    // The implementation object is on the slot and depends on the slot's
    // children: they go together in clearContents. External consumers retire
    // first.
    const auto dependents = collectExternalDependents();
    // An ancestor consumer would retire the slot itself; require an external
    // branch rebuild instead of silently removing the handle being replaced.
    for (auto dependent : dependents)
      if (nodeSystem_.ops.isUnder(id, dependent))
        throw Exception<NodeFactory>("Slot replacement would retire its owner; "
                                     "rebuild the owning branch");
    nodeSystem_.registry.require(id).object.building = true;
    nodeSystem_.exports.remove(id);
    if (const auto scope = nodeSystem_.context.findScope(id);
        scope != InvalidContextScopeId)
      nodeSystem_.context.destroyScope(scope);
    for (NodeId child : subtree | std::views::reverse) {
      if (!nodeSystem_.registry.get(child))
        continue;
      nodeSystem_.context.removeTarget(child);
      nodeSystem_.exports.remove(child);
      nodeSystem_.choices.onNodeRemoved(child);
    }
    for (auto dependent : dependents)
      nodeSystem_.ops.retireBranch(dependent);
    bool ready = nodeSystem_.ops.retireObject(id);
    for (NodeId child : subtree | std::views::reverse)
      if (nodeSystem_.registry.get(child))
        ready = nodeSystem_.ops.retireObject(child) && ready;
    if (!dependents.empty() || !ready)
      return false;
  }

  const auto checkRetained = [&](NodeId target) {
    for (NodeId dependent : nodeSystem_.dependencies.dependents(target))
      if (!inSlotSubtree(dependent) &&
          nodeSystem_.dependencies.retained(dependent, target))
        throw Exception<NodeFactory>(
            "Cannot replace slot #{} while constructor/export dependencies "
            "exist",
            id);
  };
  checkRetained(id);
  for (NodeId child : subtree)
    checkRetained(child);

  nodeSystem_.ops.clearContents(id);
  nodeSystem_.dependencies.clearDependencies(id);
  nodeSystem_.exports.remove(id);
  if (const auto scope = nodeSystem_.context.findScope(id);
      scope != InvalidContextScopeId)
    nodeSystem_.context.destroyScope(scope);
  try {
    constructObject(id, impl);
  } catch (...) {
    nodeSystem_.ops.clearContents(id);
    nodeSystem_.dependencies.clearDependencies(id);
    nodeSystem_.exports.remove(id);
    if (const auto scope = nodeSystem_.context.findScope(id);
        scope != InvalidContextScopeId)
      nodeSystem_.context.destroyScope(scope);
    throw;
  }
  return true;
}

void NodeFactory::share(NodeId id, BlueprintId api) {
  const auto &node = nodeSystem_.registry.require(id);
  nodeSystem_.blueprints.require(api);

  if (node.state == NodeState::Retiring)
    throw Exception<NodeFactory>("Node #{} is retiring", id);

  if (!nodeSystem_.blueprints.isA(node.bp, api) &&
      !nodeSystem_.blueprints.isA(node.object.bp, api))
    throw Exception<NodeFactory>(
        "'{}' does not implement '{}'",
        nodeSystem_.blueprints.require(node.type()).name,
        nodeSystem_.blueprints.require(api).name);

  NodeId root = id;
  while (nodeSystem_.registry.require(root).parent != InvalidNodeId)
    root = nodeSystem_.registry.require(root).parent;

  const ContextScopeId scope = nodeSystem_.context.createScope(root);
  const RoleId role =
      nodeSystem_.context.role(nodeSystem_.blueprints.require(api).name);

  // No choice param at the root: a focus point declares one, an ambiguous use
  // asks for it.
  nodeSystem_.context.addCandidate(scope, role, id);
}

} // namespace Lattice
