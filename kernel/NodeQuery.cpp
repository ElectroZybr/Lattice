#include <Lattice/kernel/NodeQuery.hpp>

#include <format>
#include <string>
#include <vector>

#include <Lattice/kernel/Blueprints.hpp>
#include <Lattice/kernel/NodeContext.hpp>
#include <Lattice/kernel/NodeRegistry.hpp>
#include <lattice-tools/Exception.hpp>

namespace Lattice {

bool NodeQuery::provides(NodeId id, BlueprintId api) const {
  const auto &node = registry_.require(id);

  if (node.state == NodeState::Retiring)
    return false;

  return blueprints_.isA(node.bp, api) || blueprints_.isA(node.object.bp, api);
}

NodeId NodeQuery::find(NodeId from, BlueprintId api,
                       std::string_view instance) const {
  blueprints_.require(api);
  if (registry_.require(from).state == NodeState::Retiring)
    return InvalidNodeId;

  for (NodeId current = from; current != InvalidNodeId;
       current = registry_.require(current).parent) {
    std::vector<NodeId> matches;
    for (NodeId child : registry_.children(current)) {
      const auto &node = registry_.require(child);

      if (node.name != instance)
        continue;

      if (provides(child, api))
        matches.push_back(child);
    }
    if (matches.size() == 1)
      return matches.front();
    if (matches.size() > 1) {
      std::string candidates;
      for (const NodeId id : matches) {
        const auto &node = registry_.require(id);
        const auto bpName = node.type() != InvalidBlueprintId
                                ? blueprints_.require(node.type()).name
                                : std::string{};
        candidates += std::format("\n- {}:{} (#{})", bpName, node.name, id);
      }
      throw Exception<NodeQuery>(
          "Ambiguous '{}' with instance '{}' under #{}; candidates:{}",
          blueprints_.require(api).name, instance, current, candidates);
    }
  }

  return InvalidNodeId;
}

NodeId NodeQuery::require(NodeId from, BlueprintId api,
                          std::string_view instance) const {
  const NodeId id = find(from, api, instance);

  if (id == InvalidNodeId)
    throw Exception<NodeQuery>("Object '{}' with instance '{}' not found",
                               blueprints_.require(api).name, instance);

  if (!resolve(id, api))
    throw Exception<NodeQuery>("Slot '{}' with instance '{}' is empty",
                               blueprints_.require(api).name, instance);

  return id;
}

NodeId NodeQuery::find(NodeId from, std::string_view api,
                       std::string_view instance) const {
  const BlueprintId id = blueprints_.resolve(api);
  return id == InvalidBlueprintId ? InvalidNodeId : find(from, id, instance);
}

NodeId NodeQuery::require(NodeId from, std::string_view api,
                          std::string_view instance) const {
  const BlueprintId id = blueprints_.resolve(api);

  if (id == InvalidBlueprintId)
    throw Exception<NodeQuery>("Unknown blueprint '{}'", api);

  return require(from, id, instance);
}

std::vector<NodeId> NodeQuery::collect(NodeId from, BlueprintId api) const {
  registry_.require(from);
  blueprints_.require(api);

  std::vector<NodeId> result;

  auto walk = [&](auto &&self, NodeId current) -> void {
    if (registry_.require(current).state == NodeState::Retiring)
      return;

    if (provides(current, api))
      result.push_back(current);

    for (NodeId child : registry_.children(current))
      self(self, child);
  };

  walk(walk, from);

  return result;
}

std::vector<NodeId> NodeQuery::collect(NodeId from,
                                       std::string_view api) const {
  const BlueprintId id = blueprints_.resolve(api);

  if (id == Blueprints::InvalidId)
    return {};

  return collect(from, id);
}

NodeId NodeQuery::objectNode(NodeId id) const {
  const auto *node = registry_.get(id);
  if (!node || node->state == NodeState::Retiring || node->object.building)
    return InvalidNodeId;
  return node->object.ptr ? id : InvalidNodeId;
}

void *NodeQuery::resolve(NodeId id, BlueprintId api) const {
  const auto object = objectNode(id);
  if (object == InvalidNodeId)
    return nullptr;
  const auto &node = registry_.require(object);
  return blueprints_.cast(node.object.bp, api, node.object.ptr);
}

void *NodeQuery::resolve(NodeId id, std::string_view api) const {
  const BlueprintId bp = blueprints_.resolve(api);

  if (bp == Blueprints::InvalidId)
    return nullptr;

  return resolve(id, bp);
}

NodeId NodeQuery::shared(NodeId from, BlueprintId api) const {
  const RoleId role = context_.findRole(blueprints_.require(api).name);
  if (role == InvalidRoleId)
    throw Exception<NodeQuery>("Shared '{}' not found",
                               blueprints_.require(api).name);

  const auto result = context_.use(context_.nearestScope(from), role);
  if (result.state == ContextResolutionState::Ambiguous) {
    std::string candidates;
    for (const NodeId candidate : result.candidates) {
      std::string path;
      for (NodeId current = candidate; current != InvalidNodeId;
           current = registry_.require(current).parent)
        path.insert(0, "/" + std::string(registry_.require(current).name));
      candidates += "\n- " + path;
    }
    throw Exception<NodeQuery>("Shared '{}' is ambiguous; focus one of:{}",
                               blueprints_.require(api).name, candidates);
  }
  if (result.state == ContextResolutionState::Missing)
    throw Exception<NodeQuery>("Shared '{}' not found",
                               blueprints_.require(api).name);
  return result.target;
}

} // namespace Lattice
