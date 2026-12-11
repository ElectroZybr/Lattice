#include <Lattice/kernel/Blueprints.hpp>
#include <Lattice/kernel/NodeContext.hpp>
#include <Lattice/kernel/NodeOps.hpp>
#include <Lattice/kernel/NodeRegistry.hpp>
#include <Lattice/kernel/NodeSystem.hpp>
#include <Lattice/kernel/NodeViews.hpp>
#include <Lattice/kernel/PackageManager.hpp>
#include <algorithm>
#include <chrono>
#include <exception>
#include <format>
#include <lattice-messages/Messages.hpp>
#include <ranges>
#include <thread>

namespace Lattice {

void NodeOps::bindObjectOps(NodeId id, const BlueprintOps *ops) {
  if (lifecycle_.size() <= id)
    lifecycle_.resize(id + 1);
  lifecycle_[id].ops = ops;
}

const BlueprintOps *NodeOps::objectOps(NodeId id) const noexcept {
  return id < lifecycle_.size() ? lifecycle_[id].ops : nullptr;
}

void NodeOps::bindService(NodeId id, std::unique_ptr<ServiceRunner> execution) {
  const auto &node = nodeSystem_.registry.require(id);
  if (node.state != NodeState::Active || !node.object.constructed)
    throw Exception<NodeOps>("Service requires an active constructed object");
  if (lifecycle_.size() <= id)
    lifecycle_.resize(id + 1);
  if (lifecycle_[id].service)
    throw Exception<NodeOps>("Object #{} already declares a service", id);
  lifecycle_[id].service = std::move(execution);
}

ServiceRunner *NodeOps::service(NodeId id) const {
  return id < lifecycle_.size() ? lifecycle_[id].service.get() : nullptr;
}

void NodeOps::bindStatus(NodeId id, const Status &status) {
  const auto &node = nodeSystem_.registry.require(id);
  if (node.state != NodeState::Active || !node.object.constructed)
    throw Exception<NodeOps>("Status requires an active constructed object");
  if (lifecycle_.size() <= id)
    lifecycle_.resize(id + 1);
  if (lifecycle_[id].status)
    throw Exception<NodeOps>("Object #{} already shows a status", id);
  lifecycle_[id].status = &status;
}

const Status *NodeOps::status(NodeId id) const {
  if (id >= lifecycle_.size())
    return nullptr;
  const auto &lifecycle = lifecycle_[id];
  if (lifecycle.status)
    return lifecycle.status;
  return lifecycle.service ? &lifecycle.service->status() : nullptr;
}

uint64_t NodeOps::observeStatus(
    std::function<void(NodeId, const Status::Snapshot &)> callback) {
  const auto token = nextStatusObserver_++;
  statusObservers_.emplace_back(
      token,
      std::make_shared<std::function<void(NodeId, const Status::Snapshot &)>>(
          std::move(callback)));
  return token;
}

void NodeOps::unobserveStatus(uint64_t token) {
  std::erase_if(statusObservers_,
                [&](const auto &entry) { return entry.first == token; });
}

void NodeOps::maintainStatuses() {
  const auto now = std::chrono::steady_clock::now();
  for (NodeId id = 0; id < lifecycle_.size(); ++id) {
    auto &lifecycle = lifecycle_[id];
    if (auto *service = lifecycle.service.get();
        service && service->running() && service->beats()) {
      const auto snapshot = service->status().read();
      if (snapshot.state == Status::State::Ready &&
          now - snapshot.updated > stallTimeout_)
        service->status().set(Status::State::Stalled, "no idle checkpoint");
    }
    const auto *status = this->status(id);
    if (!status)
      continue;
    const auto snapshot = status->read();
    if (snapshot.changes == lifecycle.reportedChanges)
      continue;
    lifecycle.reportedChanges = snapshot.changes;
    // Observers may unsubscribe while called: they run from a copy.
    auto observers = statusObservers_;
    for (const auto &[token, callback] : observers)
      (*callback)(id, snapshot);
  }
}

std::vector<NodeId> NodeOps::services(NodeId root) const {
  auto nodes = collectTree(root);
  nodes.insert(nodes.begin(), root);
  std::erase_if(nodes, [this](NodeId id) { return !service(id); });
  return nodes;
}

void NodeOps::onMaintain(NodeId id, std::function<void(void *)> callback) {
  const auto &node = nodeSystem_.registry.require(id);
  if (node.state != NodeState::Active || !node.object.constructed)
    throw Exception<NodeOps>(
        "Maintenance requires an active constructed object");
  if (lifecycle_.size() <= id)
    lifecycle_.resize(id + 1);
  lifecycle_[id].maintain = std::move(callback);
}

void NodeOps::maintainObjects() {
  if (maintainingObjects_)
    return;
  maintainingObjects_ = true;
  struct Guard {
    bool &active;
    ~Guard() { active = false; }
  } guard{maintainingObjects_};
  std::vector<std::pair<NodeId, uint64_t>> pending;
  for (NodeId id = 0; id < lifecycle_.size(); ++id)
    if (lifecycle_[id].maintain && nodeSystem_.registry.get(id))
      pending.emplace_back(id, nodeSystem_.registry.generation(id));
  for (auto [id, generation] : pending) {
    void *object = nullptr;
    {
      const auto *node = nodeSystem_.registry.get(id);
      if (!node || node->state != NodeState::Active ||
          !node->object.constructed ||
          nodeSystem_.registry.generation(id) != generation)
        continue;
      object = node->object.ptr;
    }
    auto callback = lifecycle_[id].maintain;
    if (callback) {
      maintainingObject_ = id;
      struct Reset {
        NodeId &id;
        ~Reset() { id = InvalidNodeId; }
      } reset{maintainingObject_};
      callback(object);
    }
  }
}

void NodeOps::onRetire(NodeId id, std::function<void(void *)> callback) {
  const auto &node = nodeSystem_.registry.require(id);
  if (node.state != NodeState::Active || !node.object.constructed)
    throw Exception<NodeOps>(
        "Lifecycle can only be bound to an active constructed object");
  if (lifecycle_.size() <= id)
    lifecycle_.resize(id + 1);
  lifecycle_[id].retire = std::move(callback);
}

void NodeOps::readyToDestroy(NodeId id,
                             std::function<bool(const void *)> callback) {
  const auto &node = nodeSystem_.registry.require(id);
  if (node.state != NodeState::Active || !node.object.constructed)
    throw Exception<NodeOps>(
        "Lifecycle can only be bound to an active constructed object");
  if (lifecycle_.size() <= id)
    lifecycle_.resize(id + 1);
  lifecycle_[id].ready = std::move(callback);
}

void NodeOps::beginRetire(NodeId id) {
  const auto object = nodeSystem_.registry.require(id).object;
  if (!object.ptr || !object.constructed)
    return;
  if (lifecycle_.size() <= id)
    lifecycle_.resize(id + 1);
  if (lifecycle_[id].retireCalled)
    return;
  lifecycle_[id].retireCalled = true;
  // Copy callbacks before invoking user code, which can grow registry storage.
  const auto callback = lifecycle_[id].retire;
  if (auto *execution = service(id))
    execution->retire();
  if (callback)
    callback(object.ptr);
}

bool NodeOps::isReadyToDestroy(NodeId id) const {
  if (id == maintainingObject_)
    return false;
  const auto *node = nodeSystem_.registry.get(id);
  if (!node || !node->object.ptr || !node->object.constructed)
    return true;
  if (auto *execution = service(id); execution && !execution->readyToDestroy())
    return false;
  const auto callback = id < lifecycle_.size() ? lifecycle_[id].ready : nullptr;
  return !callback || callback(node->object.ptr);
}

NodeId NodeOps::resolvePath(NodeId from, std::string_view path) const {
  NodeId current = from;

  size_t begin = 0;

  while (begin < path.size()) {
    size_t end = path.find('/', begin);
    if (end == std::string_view::npos)
      end = path.size();

    const std::string_view name = path.substr(begin, end - begin);

    if (!name.empty()) {
      current = nodeSystem_.registry.find(name, current);

      if (current == InvalidNodeId)
        return InvalidNodeId;
    }

    begin = end + 1;
  }

  return current;
}

NodeId NodeOps::root(NodeId id) const {
  nodeSystem_.registry.require(id);

  while (nodeSystem_.registry.require(id).parent != InvalidNodeId)
    id = nodeSystem_.registry.require(id).parent;

  return id;
}

bool NodeOps::isUnder(NodeId id, NodeId ancestor) const {
  while (id != InvalidNodeId) {
    if (id == ancestor)
      return true;

    id = nodeSystem_.registry.require(id).parent;
  }

  return false;
}

std::vector<NodeId> NodeOps::collectTree(NodeId id) const {
  std::vector<NodeId> result;

  auto collect = [&](auto &&self, NodeId current) -> void {
    for (NodeId child : nodeSystem_.registry.children(current)) {
      result.push_back(child);
      self(self, child);
    }
  };

  collect(collect, id);
  return result;
}

std::vector<NodeId> NodeOps::collectRemovalClosure(NodeId id) const {
  nodeSystem_.registry.require(id);

  std::vector<NodeId> result;
  std::vector<bool> included(nodeSystem_.registry.size(), false);

  auto addBranch = [&](auto &&self, NodeId root) -> void {
    const auto *node = nodeSystem_.registry.get(root);
    if (!node || included[root])
      return;

    included[root] = true;
    result.push_back(root);

    for (NodeId child : nodeSystem_.registry.children(root))
      self(self, child);
  };

  addBranch(addBranch, id);

  for (size_t index = 0; index < result.size(); ++index) {
    for (NodeId dependent : nodeSystem_.dependencies.dependents(result[index]))
      addBranch(addBranch, dependent);
  }

  return result;
}

void NodeOps::retireBranch(NodeId id) {
  if (!nodeSystem_.registry.get(id))
    return;

  std::vector<NodeId> closure = collectRemovalClosure(id);
  std::vector<NodeId> newlyRetiring;

  for (NodeId nodeId : closure) {
    auto *node = nodeSystem_.registry.get(nodeId);
    if (!node || node->state == NodeState::Retiring)
      continue;

    node->state = NodeState::Retiring;
    nodeSystem_.context.removeTarget(nodeId);
    nodeSystem_.exports.remove(nodeId);
    newlyRetiring.push_back(nodeId);
  }
  for (NodeId nodeId : newlyRetiring)
    invalidate(nodeId);

  size_t destination = retiring_.size();
  for (size_t index = 0; index < retiring_.size();) {
    const bool overlaps =
        std::ranges::any_of(retiring_[index], [&closure](NodeId queued) {
          return std::ranges::find(closure, queued) != closure.end();
        });

    if (!overlaps) {
      ++index;
      continue;
    }

    if (destination == retiring_.size()) {
      destination = index;
      ++index;
      continue;
    }

    auto &target = retiring_[destination];
    for (NodeId queued : retiring_[index])
      if (std::ranges::find(target, queued) == target.end())
        target.push_back(queued);
    retiring_.erase(retiring_.begin() + static_cast<std::ptrdiff_t>(index));
  }

  if (destination == retiring_.size()) {
    retiring_.push_back(std::move(closure));
  } else {
    auto &target = retiring_[destination];
    for (NodeId nodeId : closure)
      if (std::ranges::find(target, nodeId) == target.end())
        target.push_back(nodeId);
  }
  ++retiringVersion_;

  std::exception_ptr failure;
  for (NodeId nodeId : newlyRetiring | std::views::reverse) {
    if (!nodeSystem_.registry.get(nodeId))
      continue;
    try {
      beginRetire(nodeId);
    } catch (...) {
      if (!failure)
        failure = std::current_exception();
    }
  }

  if (failure)
    std::rethrow_exception(failure);
}

size_t NodeOps::collectRetired() {
  size_t collected = 0;

  for (size_t index = 0; index < retiring_.size();) {
    const auto batch = retiring_[index];
    const uint64_t version = retiringVersion_;
    const auto ready = std::ranges::all_of(
        batch, [this](NodeId nodeId) { return isReadyToDestroy(nodeId); });
    if (retiringVersion_ != version) {
      index = 0;
      continue;
    }

    if (!ready) {
      ++index;
      continue;
    }

    auto nodes = std::move(retiring_[index]);
    retiring_.erase(retiring_.begin() + static_cast<std::ptrdiff_t>(index));
    ++retiringVersion_;
    ++collected;

    // Let owners stop and destroy their objects while owned dependencies live.
    for (NodeId nodeId : nodes) {
      if (!nodeSystem_.registry.get(nodeId))
        continue;
      const auto parent = nodeSystem_.registry.require(nodeId).parent;
      if (std::ranges::find(nodes, parent) != nodes.end())
        continue;
      destroyBranch(nodeId);
    }
  }

  return collected;
}

void NodeOps::enqueueChangedRoles() {
  for (const RoleId role : nodeSystem_.context.changedRoles())
    for (const auto &[observer, observed] : roleObservations_)
      if (observed == role &&
          std::ranges::find(dirty_, observer) == dirty_.end())
        dirty_.push_back(observer);
}

void NodeOps::maintain() {
  nodeSystem_.exports.flushChanged();
  // Reconfigure any slot/tree/Context changes made before maintain() so
  // onMaintain callbacks never read stale pointers to destroyed objects.
  enqueueChangedRoles();
  reconfigure();
  maintainObjects();
  maintainStatuses();
  // A Context change reconfigures only the branches whose configure read that
  // role; tree changes were marked when they happened.
  enqueueChangedRoles();
  // Before destruction: configured objects drop retiring nodes while they still
  // live.
  reconfigure();
  collectRetired();
  if (nodeSystem_.packages)
    nodeSystem_.packages->finishUnloads();
  // Slots: replacements whose old implementation has gone, single
  // implementations.
  nodeSystem_.choices.maintain();
  reconfigure();
  nodeSystem_.context.notifyChanges();
  reportBuilds();
}

uint64_t NodeOps::observeBuilds(std::function<void()> callback) {
  const auto token = nextBuildObserver_++;
  buildObservers_.emplace_back(
      token, std::make_shared<std::function<void()>>(std::move(callback)));
  return token;
}

void NodeOps::unobserveBuilds(uint64_t token) {
  std::erase_if(buildObservers_,
                [&](const auto &entry) { return entry.first == token; });
}

void NodeOps::reconnectBrokenLinks() {
  if (!nodeSystem_.exports.hasBrokenLinks())
    return;
  const auto broken = nodeSystem_.exports.brokenLinks();
  const std::vector<ExportId> ids(broken.begin(), broken.end());
  ExportsView view{nodeSystem_};
  for (const ExportId id : ids) {
    const Export *entry = nodeSystem_.exports.get(id);
    if (!entry || entry->owner == InvalidNodeId)
      continue;
    const ExportLink *lnk = nodeSystem_.exports.link(id);
    if (!lnk || lnk->target != InvalidExportId || lnk->name.empty())
      continue;
    const std::string linkName = lnk->name;
    const std::string exportName = entry->name;
    int8_t component = -1;
    std::vector<std::string> candidates;
    const ExportId target =
        view.findLinked(entry->owner, linkName, candidates, component);
    if (target == InvalidExportId || !candidates.empty())
      continue;
    if (nodeSystem_.exports.reconnect(id, target, linkName, component))
      Message::info("Exports", "'{}' reconnected to '{}'", exportName,
                    linkName);
  }
}

void NodeOps::reportBuilds() {
  if (reporting_ || composing())
    return;
  reporting_ = true;
  struct Done {
    bool &active;
    ~Done() { active = false; }
  } done{reporting_};
  while (reportedGeneration_ != nodeSystem_.registry.lastGeneration() ||
         reportedExports_ != nodeSystem_.exports.size()) {
    reportedGeneration_ = nodeSystem_.registry.lastGeneration();
    reportedExports_ = nodeSystem_.exports.size();
    reconnectBrokenLinks();
    // A copy: callbacks may observe or unobserve; an unobserved one is not
    // called.
    const auto observers = buildObservers_;
    for (const auto &[token, callback] : observers)
      if (std::ranges::any_of(buildObservers_, [&](const auto &entry) {
            return entry.first == token;
          }))
        (*callback)();
  }
}

bool NodeOps::configurable(NodeId id) const {
  const auto *node = nodeSystem_.registry.get(id);
  if (!node || node->state != NodeState::Active)
    return false;
  const BlueprintId composition = node->composition();
  const auto *blueprint = nodeSystem_.blueprints.get(composition);
  return blueprint && blueprint->meta.configure &&
         std::ranges::find(composing_, id) == composing_.end();
}

void NodeOps::invalidate(NodeId changed) {
  const auto mark = [this](NodeId id) {
    if (std::ranges::find(dirty_, id) == dirty_.end())
      dirty_.push_back(id);
  };
  for (NodeId current = changed; current != InvalidNodeId;) {
    const auto *node = nodeSystem_.registry.get(current);
    if (!node)
      break;
    if (configurable(current) ||
        std::ranges::find(composing_, current) != composing_.end())
      mark(current);
    current = node->parent;
  }
  for (const auto &[observer, observed] : observations_)
    if (observed == changed)
      mark(observer);
}

void NodeOps::observe(NodeId observer, NodeId observed) {
  if (observer == InvalidNodeId || observed == InvalidNodeId)
    return;
  const std::pair entry{observer, observed};
  if (std::ranges::find(observations_, entry) == observations_.end())
    observations_.push_back(entry);
}

void NodeOps::observeRole(NodeId observer, RoleId role) {
  if (observer == InvalidNodeId || role == InvalidRoleId)
    return;
  const std::pair entry{observer, role};
  if (std::ranges::find(roleObservations_, entry) == roleObservations_.end())
    roleObservations_.push_back(entry);
}

void NodeOps::beginCompose(NodeId id) { composing_.push_back(id); }

void NodeOps::abortCompose(NodeId id) noexcept {
  std::erase(composing_, id);
  std::erase(dirty_, id);
}

void NodeOps::endCompose(NodeId id) {
  std::erase(composing_, id);
  if (!configurable(id))
    return;
  if (std::ranges::find(configured_, id) == configured_.end())
    configured_.push_back(id);
  configure(id);
}

void NodeOps::configure(NodeId id) {
  std::erase(dirty_, id);
  std::erase_if(observations_,
                [id](const auto &entry) { return entry.first == id; });
  std::erase_if(roleObservations_,
                [id](const auto &entry) { return entry.first == id; });
  const auto &node = nodeSystem_.registry.require(id);
  const BlueprintId composition = node.composition();
  const auto configure =
      nodeSystem_.blueprints.require(composition).meta.configure;
  try {
    configure(::NodeConfigure{id, nodeSystem_, id});
  } catch (const ExceptionBase &) {
    throw;
  } catch (const std::exception &error) {
    throw Exception<NodeOps>("configure of '{}' failed: {}", stringPath(id),
                             error.what());
  }
}

void NodeOps::reconfigure() {
  if (reconfiguring_)
    return;
  reconfiguring_ = true;
  struct Guard {
    bool &flag;
    ~Guard() { flag = false; }
  } guard{reconfiguring_};
  std::erase_if(configured_,
                [this](NodeId id) { return !nodeSystem_.registry.get(id); });
  // configure only assigns values, but one may still disturb another: bound the
  // passes.
  for (size_t calls = 0; !dirty_.empty(); ++calls) {
    if (calls > 64 * (configured_.size() + 1))
      throw Exception<NodeOps>(
          "configure does not settle: branches keep invalidating each other");
    const NodeId id = dirty_.front();
    if (!configurable(id)) {
      std::erase(dirty_, id);
      continue;
    }
    configure(id);
  }
}

void NodeOps::destroyBranch(NodeId id) {
  if (!nodeSystem_.registry.get(id) ||
      std::ranges::find(destroying_, id) != destroying_.end())
    return;
  destroying_.push_back(id);
  struct DestroyGuard {
    std::vector<NodeId> &active;
    NodeId id;
    ~DestroyGuard() { std::erase(active, id); }
  } guard{destroying_, id};

  // Retained C++ references must remain valid through consumer destruction,
  // even when ownership places consumers in an earlier sibling branch.
  const auto dependentSpan = nodeSystem_.dependencies.dependents(id);
  const std::vector<NodeId> dependents(dependentSpan.begin(),
                                       dependentSpan.end());
  for (NodeId dependent : dependents)
    if (nodeSystem_.dependencies.retained(dependent, id) &&
        nodeSystem_.registry.get(dependent) && !isUnder(id, dependent))
      destroyBranch(dependent);

  if (!nodeSystem_.registry.get(id))
    return;

  std::string label;
  {
    const auto &dying = nodeSystem_.registry.require(id);
    if (const auto *bp = dying.bp != InvalidBlueprintId
                             ? nodeSystem_.blueprints.get(dying.bp)
                             : nullptr)
      label += bp->name;
    if (!dying.name.empty())
      label += std::format(":{}", dying.name);
  }

  nodeSystem_.registry.require(id).state = NodeState::Retiring;
  nodeSystem_.context.removeTarget(id);
  nodeSystem_.exports.remove(id);
  nodeSystem_.choices.onNodeRemoved(id);

  clearContents(id);

  if (const ContextScopeId scope = nodeSystem_.context.findScope(id);
      scope != InvalidContextScopeId)
    nodeSystem_.context.destroyScope(scope);

  const NodeId parent = nodeSystem_.registry.require(id).parent;
  nodeSystem_.dependencies.removeNode(id);
  nodeSystem_.registry.destroy(id);
  Message::info("NodeOps", "removed node '{}'", label);
  std::erase(dirty_, id);
  std::erase(configured_, id);
  std::erase_if(observations_, [id](const auto &entry) {
    return entry.first == id || entry.second == id;
  });
  std::erase_if(roleObservations_,
                [id](const auto &entry) { return entry.first == id; });
  invalidate(parent);
  // Destruction outside maintain (slot replacement, rollback): rewire
  // immediately, so configured objects never keep a destroyed node.
  if (destroying_.size() == 1)
    reconfigure();
}

bool NodeOps::retireObject(NodeId id) {
  beginRetire(id);
  return isReadyToDestroy(id);
}

void NodeOps::clearContents(NodeId id) {
  if (id == maintainingObject_)
    throw Exception<NodeOps>(
        "Cannot synchronously destroy node #{} from its own onMaintain", id);
  beginRetire(id);
  if (service(id) || (id < lifecycle_.size() && lifecycle_[id].ready))
    while (!isReadyToDestroy(id))
      std::this_thread::sleep_for(std::chrono::milliseconds(1));

  if (id < lifecycle_.size()) {
    auto execution = std::move(lifecycle_[id].service);
    execution
        .reset(); // Join while the object and its dependencies still exist.
  }

  const auto children =
      std::vector<NodeId>(nodeSystem_.registry.children(id).begin(),
                          nodeSystem_.registry.children(id).end());

  const auto object = nodeSystem_.registry.require(id).object;
  // Writes handed to the object's thread land before the object goes.
  nodeSystem_.exports.settle(id);

  if (object.ptr) {
    const auto *ops = objectOps(id);
    if (!ops)
      ops = nodeSystem_.blueprints.require(object.bp).meta.ops;

    if (ops) {
      if (object.constructed && ops->destroy)
        ops->destroy(object.ptr);
      else if (!object.constructed && ops->deallocate)
        ops->deallocate(object.ptr);
    }

    nodeSystem_.registry.require(id).object = {};
  }
  nodeSystem_.registry.require(id).object = {};
  for (NodeId child : children | std::views::reverse)
    if (nodeSystem_.registry.get(child))
      destroyBranch(child);
  if (nodeSystem_.registry.require(id).kind == NodeKind::Slot)
    nodeSystem_.registry.require(id).choice = InvalidBlueprintId;
  if (id < lifecycle_.size())
    lifecycle_[id] = {};
}

std::string NodeOps::stringPath(NodeId id) const {
  std::vector<NodeId> path;

  for (NodeId current = id; current != InvalidNodeId;
       current = nodeSystem_.registry.require(current).parent)
    path.push_back(current);

  std::ranges::reverse(path);

  std::string result;

  for (NodeId current : path) {
    const auto &node = nodeSystem_.registry.require(current);

    if (!result.empty())
      result += '/';

    if (node.type() == InvalidBlueprintId) {
      result += node.name;
      continue;
    }

    const auto name = nodeSystem_.blueprints.require(node.type()).shortName();

    if (node.name.empty())
      result += name;
    else
      result += std::format("{}:{}", name, node.name);
  }

  return result;
}

} // namespace Lattice
