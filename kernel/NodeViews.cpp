#include <Lattice/kernel/NodeViews.hpp>

#include <algorithm>
#include <format>

#include <Lattice/kernel/NodeSystem.hpp>

namespace {

using namespace Lattice;

void *resolveObjectPtr(NodeSystem &runtime, NodeId id,
                       std::string_view typeKey) {
  const auto type = runtime.blueprints.find(typeKey);
  if (type == InvalidBlueprintId || id == InvalidNodeId)
    return nullptr;
  const auto target = runtime.query.objectNode(id);
  const auto *entry =
      target == InvalidNodeId ? nullptr : runtime.registry.get(target);
  if (!entry || entry->state != NodeState::Active ||
      !entry->object.constructed ||
      runtime.registry.require(id).state != NodeState::Active)
    return nullptr;
  return runtime.query.resolve(id, type);
}

void *configureObserved(NodeSystem &runtime, NodeId observer, NodeId node,
                        std::string_view typeKey) {
  void *found = resolveObjectPtr(runtime, node, typeKey);
  if (found)
    runtime.ops.observe(observer, node);
  return found;
}

ContextResolution resolveFocusRole(NodeSystem &runtime, NodeId from,
                                   NodeId observer, std::string_view role) {
  const auto roleId = runtime.context.role(role);
  runtime.ops.observeRole(observer, roleId);
  const auto resolution =
      runtime.context.use(runtime.context.nearestScope(from), roleId);
  if (resolution.state == ContextResolutionState::Ambiguous) {
    std::string list;
    for (const NodeId candidate : resolution.candidates)
      list += "\n- " + runtime.ops.stringPath(candidate);
    throw Exception<::NodeConfigure>(
        "Context role '{}' is ambiguous ({} candidates); choose one of:{}",
        role, resolution.candidates.size(), list);
  }
  return resolution;
}

bool focusValidImpl(NodeSystem &runtime, ContextScopeId scope, RoleId role,
                    NodeId owner, uint64_t ownerGeneration) {
  if (!runtime.context.hasRole(role))
    return false;
  const auto *ctxScope = runtime.context.scope(scope);
  const auto *ownerNode = runtime.registry.get(owner);
  return ctxScope && ctxScope->owner == owner && ownerNode &&
         ownerNode->state == NodeState::Active &&
         runtime.registry.generation(owner) == ownerGeneration;
}

NodeId focusTargetId(NodeSystem &runtime, ContextScopeId scope, RoleId role,
                     NodeId owner, uint64_t ownerGeneration) {
  if (!focusValidImpl(runtime, scope, role, owner, ownerGeneration))
    return InvalidNodeId;
  const auto resolution = runtime.context.use(scope, role);
  return resolution ? resolution.target : InvalidNodeId;
}

bool collectionValidImpl(NodeSystem &runtime, NodeId owner,
                         uint64_t ownerGeneration) {
  if (owner == InvalidNodeId)
    return false;
  const auto *node = runtime.registry.get(owner);
  return node && node->state == NodeState::Active &&
         runtime.registry.generation(owner) == ownerGeneration;
}

std::string formatLabels(const std::vector<std::string> &labels) {
  std::string list;
  for (const auto &label : labels)
    list += (list.empty() ? "" : ", ") + label;
  return list;
}

} // namespace

namespace Lattice {

namespace detail {

NodeRefInfo referenceRaw(NodeSystem &runtime, NodeId id,
                         std::string_view typeKey) {
  const auto object = runtime.query.objectNode(id);
  const auto type = runtime.blueprints.find(typeKey);
  return {object == InvalidNodeId || type == InvalidBlueprintId
              ? nullptr
              : runtime.query.resolve(object, type),
          object,
          object == InvalidNodeId ? 0 : runtime.registry.generation(object)};
}

void *resolveHandleRaw(NodeSystem &runtime, NodeId id, uint64_t generation,
                       const void *expected, std::string_view typeKey) {
  if (!runtime.registry.get(id) ||
      runtime.registry.generation(id) != generation)
    throw Exception<NodeSystem>("Composition dependency #{} has expired", id);
  const auto type = runtime.blueprints.find(typeKey);
  void *current =
      type == InvalidBlueprintId ? nullptr : runtime.query.resolve(id, type);
  if (!current || current != expected)
    throw Exception<NodeSystem>(
        "Composition dependency #{} is no longer available", id);
  return current;
}

void retainDependency(NodeSystem &runtime, NodeId consumer, NodeId target) {
  runtime.dependencies.retain(consumer, target);
}

bool recordingMutations(NodeSystem &runtime) noexcept {
  return runtime.mutations.recording();
}

bool nodeActive(NodeSystem &runtime, NodeId id, uint64_t generation) noexcept {
  const auto *node = runtime.registry.get(id);
  return node && node->state == NodeState::Active &&
         runtime.registry.generation(id) == generation;
}

void notifyDerived(NodeSystem &runtime, ExportId id) {
  runtime.exports.notifyDerived(id);
}

void dropExport(NodeSystem &runtime, ExportId id) { runtime.exports.drop(id); }

} // namespace detail

SlotBase::SlotBase(NodeSystem &runtime, NodeId id)
    : runtime_(&runtime), id_(id),
      generation_(runtime.registry.generation(id)) {}

bool SlotBase::valid() const noexcept {
  if (!runtime_)
    return false;
  const auto *node = runtime_->registry.get(id_);
  return node && node->kind == NodeKind::Slot &&
         node->state == NodeState::Active &&
         runtime_->registry.generation(id_) == generation_;
}

void *SlotBase::getRaw(std::string_view typeKey) const {
  if (!valid())
    return nullptr;
  const auto type = runtime_->blueprints.find(typeKey);
  return type == InvalidBlueprintId ? nullptr
                                    : runtime_->query.resolve(id_, type);
}

detail::NodeRefInfo SlotBase::refRaw(std::string_view typeKey) const {
  if (!runtime_)
    throw Exception<Slot<void>>("Slot is empty");
  if (valid() && !getRaw(typeKey))
    runtime_->choices.fill(id_);
  if (valid() && !getRaw(typeKey) &&
      !runtime_->registry.require(id_).object.building &&
      runtime_->registry.require(id_).choice == InvalidBlueprintId)
    runtime_->choices.requireSlot(id_);
  if (!valid() || !getRaw(typeKey))
    throw Exception<Slot<void>>("Slot '{}' is empty, retiring, or expired",
                                runtime_->registry.get(id_)
                                    ? runtime_->registry.require(id_).name
                                    : std::string{});
  return detail::referenceRaw(*runtime_, id_, typeKey);
}

bool SlotBase::select(std::string_view name) {
  if (!valid())
    throw Exception<Slot<void>>("Slot has expired or is retiring");
  return runtime_->choices.select(id_, name);
}

CollectionBase::CollectionBase(NodeSystem &runtime, NodeId owner,
                               BlueprintId api)
    : runtime_(&runtime), owner_(owner),
      ownerGeneration_(runtime.registry.generation(owner)), api_(api) {}

bool CollectionBase::valid() const noexcept {
  return runtime_ && collectionValidImpl(*runtime_, owner_, ownerGeneration_);
}

std::vector<std::string> CollectionBase::implementations() const {
  if (!valid())
    throw Exception<Collection<void>>("Collection has expired or is retiring");
  const auto all = runtime_->blueprints.implementations(api_);
  std::vector<std::string> result;
  result.reserve(all.size());
  for (const BlueprintId id : all) {
    const auto &bp = runtime_->blueprints.require(id);
    const auto shortName = bp.shortName();
    const auto same = std::ranges::count_if(all, [&](BlueprintId other) {
      return runtime_->blueprints.require(other).shortName() == shortName;
    });
    result.push_back(same == 1 ? shortName : bp.name);
  }
  return result;
}

NodeId CollectionBase::add(std::string_view name,
                           std::string_view implementation) const {
  if (!valid())
    throw Exception<Collection<void>>("Collection has expired or is retiring");
  auto candidates = runtime_->blueprints.implementations(api_);
  const bool selfComposable = runtime_->blueprints.require(api_).meta.compose;
  BlueprintId chosen = InvalidBlueprintId;
  if (implementation.empty()) {
    if (candidates.size() == 1) {
      chosen = candidates.front();
    } else if (candidates.empty() && selfComposable) {
      chosen = api_;
    } else if (candidates.empty()) {
      throw Exception<Collection<void>>(
          "Collection of '{}' has no implementations",
          runtime_->blueprints.require(api_).name);
    } else {
      throw Exception<Collection<void>>(
          "Collection of '{}' has multiple implementations; choose one of: {}",
          runtime_->blueprints.require(api_).name,
          formatLabels(implementations()));
    }
  } else {
    if (selfComposable &&
        std::ranges::find(candidates, api_) == candidates.end())
      candidates.push_back(api_);
    std::vector<BlueprintId> matches;
    for (const BlueprintId id : candidates) {
      const auto &bp = runtime_->blueprints.require(id);
      if (bp.name == implementation || bp.shortName() == implementation)
        matches.push_back(id);
    }
    if (matches.empty())
      throw Exception<Collection<void>>(
          "'{}' is no implementation of '{}'; available: {}", implementation,
          runtime_->blueprints.require(api_).name,
          formatLabels(implementations()));
    if (matches.size() > 1) {
      std::string list;
      for (const BlueprintId id : matches)
        list +=
            (list.empty() ? "" : ", ") + runtime_->blueprints.require(id).name;
      throw Exception<Collection<void>>(
          "Implementation '{}' of '{}' is ambiguous: {}", implementation,
          runtime_->blueprints.require(api_).name, list);
    }
    chosen = matches.front();
  }
  return runtime_->builder.add(owner_, chosen, name);
}

bool CollectionBase::remove(std::string_view name) const {
  if (!valid())
    throw Exception<Collection<void>>("Collection has expired or is retiring");
  std::vector<NodeId> matches;
  for (const NodeId child : runtime_->registry.children(owner_)) {
    const auto &node = runtime_->registry.require(child);
    if (node.state == NodeState::Active && node.name == name &&
        runtime_->query.provides(child, api_))
      matches.push_back(child);
  }
  if (matches.empty())
    return false;
  if (matches.size() > 1) {
    std::string list;
    for (const NodeId id : matches)
      list += (list.empty() ? "" : ", ") + runtime_->ops.stringPath(id);
    throw Exception<Collection<void>>("Child '{}' in '{}' is ambiguous: {}",
                                      name, runtime_->ops.stringPath(owner_),
                                      list);
  }
  runtime_->builder.del(owner_, matches.front());
  return true;
}

bool CollectionBase::remove(NodeId child) const {
  if (!valid())
    throw Exception<Collection<void>>("Collection has expired or is retiring");
  const auto *node = runtime_->registry.get(child);
  if (!node || node->state != NodeState::Active || node->parent != owner_ ||
      !runtime_->query.provides(child, api_))
    return false;
  runtime_->builder.del(owner_, child);
  return true;
}

bool CollectionBase::contains(std::string_view name) const {
  if (!valid())
    return false;
  for (const NodeId child : runtime_->registry.children(owner_)) {
    const auto &node = runtime_->registry.require(child);
    if (node.state == NodeState::Active && node.name == name &&
        runtime_->query.provides(child, api_))
      return true;
  }
  return false;
}

std::vector<std::string> CollectionBase::names() const {
  if (!valid())
    return {};
  std::vector<std::string> result;
  for (const NodeId child : runtime_->registry.children(owner_)) {
    const auto &node = runtime_->registry.require(child);
    if (node.state == NodeState::Active &&
        runtime_->query.provides(child, api_))
      result.push_back(node.name);
  }
  return result;
}

detail::NodeRefInfo CollectionBase::findRaw(std::string_view name) const {
  if (!valid())
    return {};
  std::vector<NodeId> matches;
  for (const NodeId child : runtime_->registry.children(owner_)) {
    const auto &node = runtime_->registry.require(child);
    if (node.state == NodeState::Active && node.name == name &&
        runtime_->query.resolve(child, api_))
      matches.push_back(child);
  }
  if (matches.empty())
    return {};
  if (matches.size() > 1) {
    std::string list;
    for (const NodeId id : matches)
      list += (list.empty() ? "" : ", ") + runtime_->ops.stringPath(id);
    throw Exception<Collection<void>>("Child '{}' in '{}' is ambiguous: {}",
                                      name, runtime_->ops.stringPath(owner_),
                                      list);
  }
  const auto id = matches.front();
  return {runtime_->query.resolve(id, api_), id,
          runtime_->registry.generation(id)};
}

FocusBase::FocusBase(NodeSystem &runtime, ContextScopeId scope, RoleId role)
    : runtime_(&runtime), scope_(scope), role_(role) {
  const auto *context = runtime.context.scope(scope);
  if (!context)
    throw Exception<Focus<void>>("Focus requires a live branch scope");
  owner_ = context->owner;
  ownerGeneration_ = runtime.registry.generation(context->owner);
}

bool FocusBase::valid() const noexcept {
  return runtime_ &&
         focusValidImpl(*runtime_, scope_, role_, owner_, ownerGeneration_);
}

NodeId FocusBase::id() const {
  return runtime_
             ? focusTargetId(*runtime_, scope_, role_, owner_, ownerGeneration_)
             : InvalidNodeId;
}

void *FocusBase::getRaw(std::string_view typeKey) const {
  if (!runtime_)
    return nullptr;
  const auto target =
      focusTargetId(*runtime_, scope_, role_, owner_, ownerGeneration_);
  const auto type = runtime_->blueprints.find(typeKey);
  return target == InvalidNodeId || type == InvalidBlueprintId
             ? nullptr
             : runtime_->query.resolve(target, type);
}

detail::NodeRefInfo FocusBase::refRaw(std::string_view typeKey) const {
  if (!valid())
    throw Exception<Focus<void>>("Focus scope has expired or is retiring");
  const auto resolution = runtime_->context.use(scope_, role_);
  if (resolution.state == ContextResolutionState::Ambiguous)
    runtime_->choices.requireFocus(resolution.source, role_);
  if (resolution)
    runtime_->choices.fill(resolution.target);
  if (resolution.state == ContextResolutionState::Missing)
    throw Exception<Focus<void>>("Context role '{}' is missing",
                                 runtime_->context.roleName(role_));
  if (!getRaw(typeKey))
    throw Exception<Focus<void>>(
        "Context role '{}' has no available '{}' object",
        runtime_->context.roleName(role_), typeKey);
  return detail::referenceRaw(*runtime_, resolution.target, typeKey);
}

void FocusBase::setNode(NodeId targetId, std::string_view typeKey) {
  if (!valid())
    throw Exception<Focus<void>>("Focus scope has expired or is retiring");
  const auto type = runtime_->blueprints.find(typeKey);
  if (type == InvalidBlueprintId || !runtime_->query.resolve(targetId, type))
    throw Exception<Focus<void>>("Selected node does not provide '{}'",
                                 typeKey);
  if (runtime_->ops.isUnder(targetId, owner_))
    runtime_->context.addCandidate(scope_, role_, targetId);
  runtime_->context.set(scope_, role_, targetId);
}

void FocusBase::setObject(const void *object, std::string_view typeKey) {
  if (!valid())
    throw Exception<Focus<void>>("Focus scope has expired or is retiring");
  if (!object)
    throw Exception<Focus<void>>("Focus on '{}' requires an object", typeKey);
  const auto type = runtime_->blueprints.find(typeKey);
  if (type == InvalidBlueprintId)
    throw Exception<Focus<void>>("'{}' has no objects", typeKey);
  const auto matches = [&](NodeId node) {
    const auto *entry = runtime_->registry.get(node);
    return entry && entry->state == NodeState::Active &&
           runtime_->query.resolve(node, type) == object;
  };
  auto nodes = runtime_->query.collect(owner_, type);
  const auto candidates =
      runtime_->context.resolveInfo(scope_, role_).candidates;
  nodes.insert(nodes.end(), candidates.begin(), candidates.end());
  for (const NodeId node : nodes)
    if (matches(node)) {
      const NodeId targetId = runtime_->query.objectNode(node);
      if (runtime_->ops.isUnder(targetId, owner_))
        runtime_->context.addCandidate(scope_, role_, targetId);
      runtime_->context.set(scope_, role_, targetId);
      return;
    }
  throw Exception<Focus<void>>("Object is not a '{}' this scope can focus",
                               typeKey);
}

void FocusBase::observeRaw(NodeId targetOwner, uint64_t targetGeneration,
                           std::function<void()> callback) const {
  if (!valid())
    throw Exception<Focus<void>>("Focus scope has expired or is retiring");
  runtime_->context.observe(role_, targetOwner, targetGeneration,
                            std::move(callback));
}

void FocusBase::reset() {
  if (!valid())
    throw Exception<Focus<void>>("Focus scope has expired or is retiring");
  runtime_->context.reset(scope_, role_);
}

} // namespace Lattice

NodeBuild::NodeBuild(Lattice::NodeId id, Lattice::NodeSystem &nodeSystem)
    : id_(id), nodeSystem_(nodeSystem),
      generation_(nodeSystem.registry.generation(id)) {}

void NodeBuild::check() const {
  const auto *node = nodeSystem_.registry.get(id_);
  if (!node || node->state != Lattice::NodeState::Active ||
      nodeSystem_.registry.generation(id_) != generation_)
    throw Lattice::Exception<NodeBuild>(
        "Builder is moved-from, expired or retiring");
}

Lattice::Exports &NodeBuild::exportsRef() const noexcept {
  return nodeSystem_.exports;
}

void NodeBuild::registerLocalExport(std::string_view name) {
  const Lattice::ContextScopeId scope = nodeSystem_.context.createScope(id_);
  nodeSystem_.context.addCandidate(scope, nodeSystem_.context.role(name), id_);
}

void NodeBuild::registerGlobalExport(std::string_view name) {
  Lattice::NodeId root = id_;
  while (nodeSystem_.registry.require(root).parent != Lattice::InvalidNodeId)
    root = nodeSystem_.registry.require(root).parent;
  const Lattice::ContextScopeId scope = nodeSystem_.context.createScope(root);
  nodeSystem_.context.addCandidate(scope, nodeSystem_.context.role(name), id_);
}

Lattice::BlueprintId
NodeBuild::ensureObjectRaw(std::string_view name, void *(*allocate)(),
                           const Lattice::BlueprintOps *ops,
                           std::span<const BaseSpec> bases) {
  auto &blueprints = nodeSystem_.blueprints;
  const auto expose = [&](Lattice::BlueprintId id) {
    for (const auto &base : bases) {
      const auto api = blueprints.find(base.name);
      if (api == Lattice::InvalidBlueprintId)
        continue;
      auto &blueprint = blueprints.require(id);
      if (std::ranges::find(blueprint.bases, api) == blueprint.bases.end()) {
        blueprint.bases.push_back(api);
        blueprint.upcasts.push_back(base.upcast);
      }
    }
    return id;
  };
  if (const auto existing = blueprints.find(name);
      existing != Lattice::InvalidBlueprintId) {
    auto &blueprint = blueprints.require(existing);
    if (!blueprint.meta.allocate) {
      blueprint.meta.allocate = allocate;
      blueprint.meta.ops = ops;
    }
    return expose(existing);
  }
  Lattice::Blueprint blueprint{.name = std::string(name)};
  blueprint.bases.reserve(bases.size());
  blueprint.upcasts.reserve(bases.size());
  for (const auto &base : bases) {
    blueprint.bases.push_back(blueprints.find(base.name));
    blueprint.upcasts.push_back(base.upcast);
  }
  blueprint.meta.allocate = allocate;
  blueprint.meta.ops = ops;
  return expose(blueprints.create(std::move(blueprint), std::string(name)));
}

void NodeBuild::constructRaw(Lattice::BlueprintId type, ConstructFn fn,
                             void *opaque, const Lattice::BlueprintOps *ops) {
  nodeSystem_.factory.construct(id_, type, fn, opaque, ops);
}

Lattice::detail::NodeRefInfo
NodeBuild::emplaceRaw(Lattice::BlueprintId type, std::string_view instance,
                      ConstructFn fn, void *opaque,
                      const Lattice::BlueprintOps *ops) {
  const auto node =
      nodeSystem_.factory.emplace(id_, type, instance, fn, opaque, ops);
  return {nodeSystem_.factory.resolve(node, type), node,
          nodeSystem_.registry.generation(node)};
}

void NodeBuild::shareApi(Lattice::NodeId id, Lattice::BlueprintId api) {
  nodeSystem_.factory.share(id, api);
}

Lattice::detail::NodeRefInfo
NodeBuild::findChildRaw(std::string_view typeKey,
                        std::string_view instance) const {
  const auto type = nodeSystem_.blueprints.find(typeKey);
  if (type == Lattice::InvalidBlueprintId)
    return {};
  const auto node = nodeSystem_.query.find(id_, type, instance);
  return Lattice::detail::referenceRaw(nodeSystem_, node, typeKey);
}

Lattice::detail::NodeRefInfo
NodeBuild::requireChildRaw(std::string_view typeKey,
                           std::string_view instance) const {
  const auto api = nodeSystem_.blueprints.find(typeKey);
  if (api == Lattice::InvalidBlueprintId)
    throw Lattice::Exception<Lattice::NodeQuery>(
        "Object '{}' with instance '{}' not found", typeKey, instance);
  if (const auto found = nodeSystem_.query.find(id_, api, instance);
      found != Lattice::InvalidNodeId) {
    nodeSystem_.choices.fill(found);
    const auto &node = nodeSystem_.registry.require(found);
    if (node.kind == Lattice::NodeKind::Slot &&
        node.choice == Lattice::InvalidBlueprintId && !node.object.building &&
        node.state == Lattice::NodeState::Active)
      nodeSystem_.choices.requireSlot(found);
  }
  const auto node = nodeSystem_.query.require(id_, api, instance);
  return Lattice::detail::referenceRaw(nodeSystem_, node, typeKey);
}

Lattice::detail::NodeRefInfo
NodeBuild::ownerProvidingRaw(std::string_view typeKey) const {
  const auto type = nodeSystem_.blueprints.find(typeKey);
  if (type != Lattice::InvalidBlueprintId)
    for (auto node = nodeSystem_.registry.require(id_).parent;
         node != Lattice::InvalidNodeId;
         node = nodeSystem_.registry.require(node).parent) {
      const auto &current = nodeSystem_.registry.require(node);
      if (current.kind == Lattice::NodeKind::Object && current.object.ptr &&
          nodeSystem_.query.resolve(node, type))
        return Lattice::detail::referenceRaw(nodeSystem_, node, typeKey);
    }
  throw Lattice::Exception<NodeBuild>("No owner providing '{}' above node #{}",
                                      typeKey, id_);
}

void NodeBuild::collectCandidatesRaw(std::string_view role,
                                     Lattice::BlueprintId api) {
  const auto scope = nodeSystem_.context.createScope(id_);
  const auto roleId = nodeSystem_.context.role(role);
  nodeSystem_.context.collect(scope, roleId, api);
  for (const auto child : nodeSystem_.registry.children(id_)) {
    const auto &node = nodeSystem_.registry.require(child);
    if (node.kind == Lattice::NodeKind::Object &&
        node.state == Lattice::NodeState::Active &&
        nodeSystem_.blueprints.isA(node.bp, api))
      nodeSystem_.context.addCandidate(scope, roleId, child);
  }
  nodeSystem_.choices.offer(scope, roleId);
}

void NodeBuild::borrowCandidatesRaw(Lattice::NodeId sourceOwner,
                                    std::string_view role) {
  const auto scope = nodeSystem_.context.createScope(id_);
  nodeSystem_.context.borrow(scope, nodeSystem_.context.role(role),
                             sourceOwner);
}

Lattice::NodeId NodeBuild::compose(std::string_view composition,
                                   std::string_view instance) {
  check();
  const auto type = nodeSystem_.blueprints.resolve(composition);
  if (type == Lattice::InvalidBlueprintId ||
      (!nodeSystem_.blueprints.require(type).meta.compose &&
       !nodeSystem_.blueprints.require(type).meta.composeSlot))
    throw Lattice::Exception<NodeBuild>("Unknown composition '{}'",
                                        composition);
  return nodeSystem_.factory.component(id_, type, instance);
}

NodeBuild NodeBuild::branch(std::string_view name) {
  check();
  return NodeBuild{nodeSystem_.factory.folder(id_, name), nodeSystem_};
}

Lattice::NodeId NodeBuild::addSlotRaw(Lattice::BlueprintId api,
                                      std::string_view instance) {
  return nodeSystem_.factory.slot(id_, api, instance);
}

Lattice::ContextScopeId NodeBuild::declareFocusRaw(std::string_view role,
                                                   Lattice::RoleId &outRole) {
  const auto scope = nodeSystem_.context.createScope(id_);
  outRole = nodeSystem_.context.role(role);
  nodeSystem_.choices.declare(scope, outRole);
  return scope;
}

void NodeBuild::setBranchFocusRaw(std::string_view role,
                                  Lattice::NodeId targetId,
                                  std::string_view targetTypeKey) {
  const auto type = nodeSystem_.blueprints.find(targetTypeKey);
  if (type == Lattice::InvalidBlueprintId ||
      !nodeSystem_.query.resolve(targetId, type))
    throw Lattice::Exception<NodeBuild>("Selected node does not provide '{}'",
                                        targetTypeKey);
  const auto scope = nodeSystem_.context.createScope(id_);
  const auto roleId = nodeSystem_.context.role(role);
  nodeSystem_.context.set(scope, roleId, targetId);
  nodeSystem_.choices.declare(scope, roleId);
}

Lattice::detail::NodeRefInfo
NodeBuild::mountSharedRaw(std::string_view typeKey) {
  const auto api = nodeSystem_.blueprints.find(typeKey);
  if (api == Lattice::InvalidBlueprintId)
    throw Lattice::Exception<Lattice::NodeQuery>("Shared '{}' not found",
                                                 typeKey);
  if (const auto role = nodeSystem_.context.findRole(typeKey);
      role != Lattice::InvalidRoleId)
    if (const auto resolution = nodeSystem_.context.use(
            nodeSystem_.context.nearestScope(id_), role);
        resolution.state == Lattice::ContextResolutionState::Ambiguous)
      nodeSystem_.choices.requireFocus(resolution.source, role);
  const auto target = nodeSystem_.query.shared(id_, api);
  nodeSystem_.choices.fill(target);
  nodeSystem_.dependencies.retain(id_, target);
  return Lattice::detail::referenceRaw(nodeSystem_, target, typeKey);
}

void NodeBuild::alias(std::string_view name, Lattice::ExportId target) {
  check();
  nodeSystem_.exports.alias(id_, name, target);
  registerLocalExport(name);
}

void NodeBuild::globalAlias(std::string_view name, Lattice::ExportId target) {
  check();
  nodeSystem_.exports.alias(id_, name, target);
  registerGlobalExport(name);
}

void NodeBuild::allowAliases() {
  check();
  nodeSystem_.exports.allowAliases(id_);
}

Lattice::ParamResult
NodeBuild::addAlias(std::string_view name, std::string_view targetPath,
                    std::span<const Lattice::Value> boundArgs) {
  check();
  return ExportsView{nodeSystem_}.addAlias(id_, name, targetPath, boundArgs);
}

Lattice::TreeView NodeBuild::tree() const {
  check();
  return Lattice::TreeView{nodeSystem_};
}

Lattice::StatusView NodeBuild::statuses() const {
  check();
  return Lattice::StatusView{nodeSystem_};
}

Lattice::MutationsView NodeBuild::mutations() const {
  check();
  return Lattice::MutationsView{nodeSystem_.mutations};
}

Lattice::PackagesView NodeBuild::packages() const {
  check();
  return Lattice::PackagesView{nodeSystem_, nodeSystem_.packages};
}

ExportsView NodeBuild::exports() const {
  check();
  return ExportsView{nodeSystem_};
}

std::string_view NodeBuild::name() const {
  check();
  return nodeSystem_.registry.require(id_).name;
}

Lattice::NodeId NodeBuild::parent() const {
  check();
  return nodeSystem_.registry.require(id_).parent;
}

Lattice::NodeKind NodeBuild::kind() const {
  check();
  return nodeSystem_.registry.require(id_).kind;
}

Lattice::BlueprintId NodeBuild::blueprint() const {
  check();
  return nodeSystem_.registry.require(id_).bp;
}

Lattice::BlueprintId NodeBuild::implementation() const {
  check();
  return nodeSystem_.registry.require(id_).object.bp;
}

void NodeBuild::executeOnRaw(
    Lattice::NodeSystem &runtime, Lattice::NodeId objectId,
    std::function<void(const std::function<void()> &)> call,
    std::function<void(std::function<void()>)> post) {
  runtime.exports.executeOn(objectId, std::move(call), std::move(post));
}

void NodeBuild::onMaintainRaw(Lattice::NodeSystem &runtime, Lattice::NodeId id,
                              std::function<void(void *)> callback) {
  runtime.ops.onMaintain(id, std::move(callback));
}

void NodeBuild::onRetireRaw(Lattice::NodeSystem &runtime, Lattice::NodeId id,
                            std::function<void(void *)> callback) {
  runtime.ops.onRetire(id, std::move(callback));
}

void NodeBuild::readyToDestroyRaw(Lattice::NodeSystem &runtime,
                                  Lattice::NodeId id,
                                  std::function<bool(const void *)> callback) {
  runtime.ops.readyToDestroy(id, std::move(callback));
}

void NodeBuild::bindStatusRaw(Lattice::NodeSystem &runtime, Lattice::NodeId id,
                              const Lattice::Status &status) {
  runtime.ops.bindStatus(id, status);
}

void NodeBuild::bindServiceRaw(
    Lattice::NodeSystem &runtime, Lattice::NodeId id,
    std::function<void(const std::function<void()> &)> run,
    std::function<void()> stop, ::ServiceLaunch launch) {
  if (runtime.ops.service(id))
    throw Lattice::Exception<Lattice::ServiceRunner>(
        "Object #{} already declares a service", id);
  runtime.ops.bindService(id, std::make_unique<Lattice::ServiceRunner>(
                                  std::move(run), std::move(stop), launch));
}

std::string_view NodeConfigure::name() const {
  return nodeSystem_->registry.require(id_).name;
}

std::string NodeConfigure::path() const {
  return nodeSystem_->ops.stringPath(id_);
}

void *NodeConfigure::objectRaw(Lattice::NodeId node,
                               std::string_view typeKey) const {
  return resolveObjectPtr(*nodeSystem_, node, typeKey);
}

std::vector<Lattice::NodeId> NodeConfigure::childrenRaw() const {
  const auto children = nodeSystem_->registry.children(id_);
  return {children.begin(), children.end()};
}

std::vector<Lattice::NodeId>
NodeConfigure::collectRaw(std::string_view typeKey) const {
  const auto type = nodeSystem_->blueprints.find(typeKey);
  if (type == Lattice::InvalidBlueprintId)
    return {};
  return nodeSystem_->query.collect(id_, type);
}

std::vector<Lattice::detail::ObservedObject>
NodeConfigure::candidatesRaw(std::string_view role,
                             std::string_view typeKey) const {
  std::vector<Lattice::detail::ObservedObject> result;
  const auto roleId = nodeSystem_->context.role(role);
  nodeSystem_->ops.observeRole(observer_, roleId);
  const auto resolution = nodeSystem_->context.resolveInfo(
      nodeSystem_->context.nearestScope(id_), roleId);
  for (const Lattice::NodeId candidate : resolution.candidates)
    if (void *found =
            configureObserved(*nodeSystem_, observer_, candidate, typeKey))
      result.push_back({found, candidate});
  return result;
}

void *NodeConfigure::findRaw(std::string_view typeKey,
                             std::string_view instance) const {
  const auto type = nodeSystem_->blueprints.find(typeKey);
  if (type == Lattice::InvalidBlueprintId)
    return nullptr;
  return configureObserved(*nodeSystem_, observer_,
                           nodeSystem_->query.find(id_, type, instance),
                           typeKey);
}

void *NodeConfigure::focusRaw(std::string_view role,
                              std::string_view typeKey) const {
  const auto resolution = resolveFocusRole(*nodeSystem_, id_, observer_, role);
  if (resolution.state == Lattice::ContextResolutionState::Missing)
    return nullptr;
  return configureObserved(*nodeSystem_, observer_, resolution.target, typeKey);
}

Lattice::NodeId NodeConfigure::focusIdRaw(std::string_view role,
                                          std::string_view typeKey) const {
  const auto resolution = resolveFocusRole(*nodeSystem_, id_, observer_, role);
  if (resolution.state == Lattice::ContextResolutionState::Missing ||
      !resolveObjectPtr(*nodeSystem_, resolution.target, typeKey))
    return Lattice::InvalidNodeId;
  nodeSystem_->ops.observe(observer_, resolution.target);
  return resolution.target;
}

void *NodeConfigure::ownerRaw(std::string_view typeKey) const {
  for (auto node = nodeSystem_->registry.require(id_).parent;
       node != Lattice::InvalidNodeId;
       node = nodeSystem_->registry.require(node).parent)
    if (resolveObjectPtr(*nodeSystem_, node, typeKey))
      return configureObserved(*nodeSystem_, observer_, node, typeKey);
  throw Lattice::Exception<NodeConfigure>(
      "No owner providing '{}' above node #{}", typeKey, id_);
}
