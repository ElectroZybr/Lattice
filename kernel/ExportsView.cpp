#include <Lattice/kernel/ExportsView.hpp>

#include <algorithm>
#include <format>

#include <Lattice/kernel/NodeSystem.hpp>

ExportsView::AvailableExports::Iterator::Iterator(
    Lattice::NodeSystem *nodeSystem, Lattice::NodeId from)
    : nodeSystem_(nodeSystem),
      scope_(nodeSystem ? nodeSystem->context.nearestScope(from)
                        : Lattice::InvalidContextScopeId),
      rootScope_(nodeSystem ? nodeSystem->context.root()
                            : Lattice::InvalidContextScopeId) {
  advance();
}

void ExportsView::AvailableExports::Iterator::advance() {
  current_ = {};
  if (!nodeSystem_)
    return;

  while (nextRole_ < nodeSystem_->context.roleCount()) {
    const Lattice::RoleId role = nextRole_++;
    if (!nodeSystem_->context.hasRole(role))
      continue;

    const Lattice::ContextResolution resolution =
        scope_ == Lattice::InvalidContextScopeId
            ? nodeSystem_->context.resolveInfo(role)
            : nodeSystem_->context.resolveInfo(scope_, role);
    if (resolution.state == Lattice::ContextResolutionState::Missing)
      continue;

    const Lattice::ContextResolution globalResolution =
        rootScope_ == Lattice::InvalidContextScopeId
            ? Lattice::ContextResolution{}
            : nodeSystem_->context.resolveInfo(rootScope_, role);

    Lattice::ExportId exportId = Lattice::InvalidExportId;
    if (resolution.state == Lattice::ContextResolutionState::Resolved) {
      exportId = nodeSystem_->exports.find(resolution.target,
                                           nodeSystem_->context.roleName(role));
      if (exportId == Lattice::InvalidExportId)
        continue;
    }

    current_ = {
        .role = role,
        .owner = resolution.target,
        .exportId = exportId,
        .scope = scope_,
        .state = resolution.state,
        .global =
            (resolution.state == Lattice::ContextResolutionState::Resolved &&
             globalResolution.state ==
                 Lattice::ContextResolutionState::Resolved &&
             resolution.target == globalResolution.target) ||
            (resolution.state == Lattice::ContextResolutionState::Ambiguous &&
             globalResolution.state ==
                 Lattice::ContextResolutionState::Ambiguous &&
             std::ranges::equal(resolution.candidates,
                                globalResolution.candidates))};
    return;
  }
}

Lattice::ParamResult ExportsView::set(const Lattice::ResolvedExport &target,
                                      const Lattice::Value &value) const {
  if (const auto *text = std::get_if<Lattice::StringPtr>(
          &static_cast<const Lattice::Value::variant &>(value));
      text && *text && !(*text)->empty()) {
    const std::string_view written = **text;
    if (written.front() == '&')
      return link(target.id, written.substr(1));
    if (written.starts_with("\\&"))
      return nodeSystem_->exports.set(
          target.id, Lattice::Value{std::string(written.substr(1))});
  }
  return nodeSystem_->exports.set(target.id, value);
}

Lattice::ParamResult ExportsView::link(Lattice::ExportId id,
                                       std::string_view name) const {
  const Lattice::Export *entry = nodeSystem_->exports.get(id);
  if (!entry || entry->owner == Lattice::InvalidNodeId)
    return Lattice::reject(Lattice::ParamError::Link,
                           std::format("no export #{}", id));
  std::vector<std::string> candidates;
  int8_t component = -1;
  const Lattice::ExportId target =
      findLinked(entry->owner, name, candidates, component);
  if (!candidates.empty())
    return Lattice::reject(
        Lattice::ParamError::Link,
        std::format("'{}' is ambiguous from '{}': choose a path", name,
                    entry->name),
        0, 0, std::move(candidates));
  if (target == Lattice::InvalidExportId)
    return Lattice::reject(
        Lattice::ParamError::Link,
        std::format("no export '{}' seen from '{}'", name, entry->name));
  return nodeSystem_->exports.link(id, target, name, component);
}

const Lattice::ExportLink *ExportsView::link(Lattice::ExportId id) const {
  return nodeSystem_->exports.link(id);
}

bool ExportsView::allowsAliases(Lattice::NodeId owner) const noexcept {
  return nodeSystem_ && nodeSystem_->exports.allowsAliases(owner);
}

bool ExportsView::isAlias(Lattice::ExportId id) const noexcept {
  return nodeSystem_ && nodeSystem_->exports.isAlias(id);
}

Lattice::ParamResult
ExportsView::addAlias(Lattice::NodeId owner, std::string_view name,
                      std::string_view targetPath,
                      std::span<const Lattice::Value> boundArgs) const {
  if (!nodeSystem_)
    return Lattice::reject(Lattice::ParamError::Link, "no runtime");
  std::vector<std::string> candidates;
  int8_t component = -1;
  const Lattice::ExportId target =
      findLinked(owner, targetPath, candidates, component);
  if (!candidates.empty())
    return Lattice::reject(
        Lattice::ParamError::Link,
        std::format("'{}' is ambiguous from '{}': choose a path", targetPath,
                    name),
        0, 0, std::move(candidates));
  return nodeSystem_->exports.addAlias(owner, name, target, targetPath,
                                       boundArgs, component);
}

void ExportsView::removeAlias(Lattice::ExportId id) const {
  if (nodeSystem_)
    nodeSystem_->exports.removeAlias(id);
}

std::vector<Lattice::PendingChoice> ExportsView::pending() const {
  return nodeSystem_->choices.pending();
}

Lattice::ParamRules ExportsView::rules(Lattice::ExportId id) const {
  return nodeSystem_->exports.rules(id);
}

uint16_t ExportsView::unit(Lattice::ExportId id) const noexcept {
  return nodeSystem_->exports.unit(id);
}

std::string_view ExportsView::unitSymbol(uint16_t unitId) const noexcept {
  return nodeSystem_->exports.unitSymbol(unitId);
}

std::string_view ExportsView::unitSymbol(Lattice::ExportId id) const noexcept {
  return nodeSystem_->exports.unitSymbol(nodeSystem_->exports.unit(id));
}

uint16_t ExportsView::unitCount() const noexcept {
  return nodeSystem_->exports.unitCount();
}

uint16_t ExportsView::internUnit(std::string_view symbol) const {
  return nodeSystem_->exports.internUnit(symbol);
}

void ExportsView::setUnit(Lattice::ExportId id, uint16_t unitId) const {
  nodeSystem_->exports.setUnit(id, unitId);
}

void ExportsView::setUnit(Lattice::ExportId id, std::string_view symbol) const {
  nodeSystem_->exports.setUnit(id, symbol);
}

bool ExportsView::locked(Lattice::ExportId id) const noexcept {
  return nodeSystem_->exports.locked(id);
}

Lattice::ParamResult ExportsView::setLocked(Lattice::ExportId id,
                                            bool value) const {
  return nodeSystem_->exports.setLocked(id, value);
}

Lattice::ParamResult
ExportsView::setRange(Lattice::ExportId id, const Lattice::ParamRange &range,
                      const std::optional<Lattice::Value> &value) const {
  return changeRange(id, range, value);
}

Lattice::ParamResult
ExportsView::resetRange(Lattice::ExportId id,
                        const std::optional<Lattice::Value> &value) const {
  return changeRange(id, std::nullopt, value);
}

std::optional<Lattice::ParamRange>
ExportsView::rangeOverride(Lattice::ExportId id) const {
  return nodeSystem_->exports.rangeOverride(id);
}

void ExportsView::reset(const Lattice::ResolvedExport &target) const {
  nodeSystem_->exports.reset(target.id);
}

Lattice::RoleId ExportsView::role(std::string_view name) const {
  return nodeSystem_->context.role(name);
}

Lattice::ResolvedExport ExportsView::resolve(Lattice::RoleId role) const {
  return resolveOwner(role, nodeSystem_->context.resolve(role));
}

Lattice::ResolvedExport ExportsView::resolve(Lattice::RoleId role,
                                             Lattice::NodeId from) const {
  const auto scope = nodeSystem_->context.nearestScope(from);
  const Lattice::NodeId owner = scope == Lattice::InvalidContextScopeId
                                    ? nodeSystem_->context.resolve(role)
                                    : nodeSystem_->context.resolve(scope, role);
  return resolveOwner(role, owner);
}

Lattice::ResolvedExport ExportsView::resolveExport(Lattice::ExportId id) const {
  return nodeSystem_->exports.get(id) ? nodeSystem_->exports.resolve(id)
                                      : Lattice::ResolvedExport{};
}

Lattice::ResolvedExport ExportsView::resolveExport(Lattice::ExportId id,
                                                   Lattice::NodeId from) const {
  const Lattice::Export *entry = nodeSystem_->exports.get(id);
  if (!entry)
    return {};

  const Lattice::RoleId role = nodeSystem_->context.findRole(entry->name);
  if (role == Lattice::InvalidRoleId)
    return {};

  const auto scope = nodeSystem_->context.nearestScope(from);
  const Lattice::NodeId owner = scope == Lattice::InvalidContextScopeId
                                    ? nodeSystem_->context.resolve(role)
                                    : nodeSystem_->context.resolve(scope, role);
  return owner == entry->owner ? nodeSystem_->exports.resolve(id)
                               : Lattice::ResolvedExport{};
}

std::vector<Lattice::ExportId> ExportsView::owned(Lattice::NodeId node) const {
  return nodeSystem_->exports.owned(node);
}

Lattice::ExportId ExportsView::find(Lattice::NodeId owner,
                                    std::string_view name) const {
  return nodeSystem_->exports.find(owner, name);
}

Lattice::NodeId ExportsView::owner(Lattice::ExportId id) const {
  const Lattice::Export *entry = nodeSystem_->exports.get(id);
  return entry ? entry->owner : Lattice::InvalidNodeId;
}

Lattice::ExportId ExportsView::size() const noexcept {
  return nodeSystem_->exports.size();
}

uint64_t ExportsView::observeParameters(
    std::function<void(Lattice::ExportId, Lattice::ParamChange)> callback)
    const {
  return nodeSystem_->exports.observeParameters(std::move(callback));
}

void ExportsView::unobserveParameters(uint64_t token) const {
  nodeSystem_->exports.unobserveParameters(token);
}

void ExportsView::invoke(Lattice::ExportId id, Lattice::ActionContext &context,
                         std::span<const Lattice::Value> arguments) const {
  nodeSystem_->exports.invoke(id, context, arguments);
}

std::optional<Lattice::ExportKind>
ExportsView::kind(Lattice::ExportId id) const {
  const Lattice::Export *entry = nodeSystem_->exports.get(id);
  return entry ? std::optional{entry->kind} : std::nullopt;
}

std::optional<Lattice::Value> ExportsView::value(Lattice::ExportId id) const {
  const Lattice::ResolvedExport resolved = nodeSystem_->exports.resolve(id);
  return resolved.get ? std::optional{resolved.get(resolved.object)}
                      : std::nullopt;
}

std::span<const Lattice::Value>
ExportsView::argumentTypes(Lattice::ExportId id) const {
  return nodeSystem_->exports.resolve(id).argumentTypes;
}

std::span<const std::string>
ExportsView::argumentNames(Lattice::ExportId id) const {
  return nodeSystem_->exports.resolve(id).argumentNames;
}

size_t ExportsView::requiredArguments(Lattice::ExportId id) const {
  return nodeSystem_->exports.resolve(id).requiredArguments;
}

bool ExportsView::global(Lattice::ExportId id) const {
  const Lattice::Export *entry = nodeSystem_->exports.get(id);
  if (!entry)
    return false;
  const Lattice::RoleId role = nodeSystem_->context.findRole(entry->name);
  if (role == Lattice::InvalidRoleId)
    return false;
  const auto resolution =
      nodeSystem_->context.resolveInfo(nodeSystem_->context.root(), role);
  return std::ranges::find(resolution.candidates, entry->owner) !=
         resolution.candidates.end();
}

std::string_view ExportsView::name(const Lattice::VisibleExport &entry) const {
  return nodeSystem_->context.roleName(entry.role);
}

std::string_view ExportsView::name(Lattice::ExportId id) const {
  const Lattice::Export *entry = nodeSystem_->exports.get(id);
  return entry ? std::string_view{entry->name} : std::string_view{};
}

std::optional<Lattice::ExportKind>
ExportsView::kind(const Lattice::VisibleExport &entry) const {
  const Lattice::Export *exportEntry = nodeSystem_->exports.get(entry.exportId);
  if (!exportEntry)
    return std::nullopt;
  return exportEntry->kind;
}

std::optional<Lattice::Value>
ExportsView::value(const Lattice::VisibleExport &entry) const {
  if (entry.exportId == Lattice::InvalidExportId)
    return std::nullopt;
  const Lattice::ResolvedExport resolved =
      nodeSystem_->exports.resolve(entry.exportId);
  if (!resolved.get)
    return std::nullopt;
  return resolved.get(resolved.object);
}

std::span<const Lattice::Value>
ExportsView::argumentTypes(const Lattice::VisibleExport &entry) const {
  if (entry.exportId == Lattice::InvalidExportId)
    return {};
  return nodeSystem_->exports.resolve(entry.exportId).argumentTypes;
}

std::span<const std::string>
ExportsView::argumentNames(const Lattice::VisibleExport &entry) const {
  if (entry.exportId == Lattice::InvalidExportId)
    return {};
  return nodeSystem_->exports.resolve(entry.exportId).argumentNames;
}

size_t
ExportsView::requiredArguments(const Lattice::VisibleExport &entry) const {
  if (entry.exportId == Lattice::InvalidExportId)
    return 0;
  return nodeSystem_->exports.resolve(entry.exportId).requiredArguments;
}

std::span<const Lattice::NodeId>
ExportsView::candidates(const Lattice::VisibleExport &entry) const {
  const Lattice::ContextResolution resolution =
      entry.scope == Lattice::InvalidContextScopeId
          ? nodeSystem_->context.resolveInfo(entry.role)
          : nodeSystem_->context.resolveInfo(entry.scope, entry.role);
  return resolution.candidates;
}

Lattice::ExportId
ExportsView::choice(const Lattice::VisibleExport &entry) const {
  const Lattice::ContextResolution resolution =
      entry.scope == Lattice::InvalidContextScopeId
          ? nodeSystem_->context.resolveInfo(entry.role)
          : nodeSystem_->context.resolveInfo(entry.scope, entry.role);
  return nodeSystem_->choices.param(resolution.source, entry.role);
}

Lattice::ExportId
ExportsView::findLinked(Lattice::NodeId owner, std::string_view name,
                        std::vector<std::string> &candidates) const {
  if (name.starts_with('/')) {
    Lattice::NodeId node = owner;
    while (nodeSystem_->registry.require(node).parent != Lattice::InvalidNodeId)
      node = nodeSystem_->registry.require(node).parent;
    const size_t last = name.rfind('/');
    for (size_t begin = 1; begin < last;) {
      const size_t end = name.find('/', begin);
      const std::string_view segment = name.substr(begin, end - begin);
      const auto children = nodeSystem_->registry.children(node);
      std::vector<Lattice::NodeId> matches;
      for (const Lattice::NodeId id : children) {
        if (nodeSystem_->registry.require(id).name == segment ||
            pathSegment(id) == segment)
          matches.push_back(id);
      }
      if (matches.empty())
        return Lattice::InvalidExportId;
      if (matches.size() > 1) {
        const std::string_view suffix = name.substr(end);
        for (const Lattice::NodeId id : matches)
          candidates.push_back(path(id) + std::string(suffix));
        return Lattice::InvalidExportId;
      }
      node = matches.front();
      begin = end + 1;
    }
    return nodeSystem_->exports.find(node, name.substr(last + 1));
  }
  if (const Lattice::ExportId own = nodeSystem_->exports.find(owner, name);
      own != Lattice::InvalidExportId)
    return own;
  const Lattice::RoleId role = nodeSystem_->context.findRole(name);
  if (role == Lattice::InvalidRoleId)
    return Lattice::InvalidExportId;
  const auto scope = nodeSystem_->context.nearestScope(owner);
  const Lattice::ContextResolution resolution =
      scope == Lattice::InvalidContextScopeId
          ? nodeSystem_->context.resolveInfo(role)
          : nodeSystem_->context.resolveInfo(scope, role);
  if (resolution.state == Lattice::ContextResolutionState::Ambiguous)
    for (const Lattice::NodeId candidate : resolution.candidates)
      candidates.push_back(path(candidate) + "/" + std::string(name));
  return resolution ? nodeSystem_->exports.find(resolution.target, name)
                    : Lattice::InvalidExportId;
}

Lattice::ExportId ExportsView::findLinked(Lattice::NodeId owner,
                                          std::string_view name,
                                          std::vector<std::string> &candidates,
                                          int8_t &component) const {
  component = -1;
  const Lattice::ExportId direct = findLinked(owner, name, candidates);
  if (direct != Lattice::InvalidExportId || !candidates.empty())
    return direct;
  std::string_view base = name;
  const int8_t comp = Lattice::detail::parseComponentSuffix(base);
  if (comp < 0)
    return Lattice::InvalidExportId;
  const Lattice::ExportId target = findLinked(owner, base, candidates);
  if (!candidates.empty()) {
    const std::string_view suffix = name.substr(name.size() - 2);
    for (std::string &candidate : candidates)
      candidate += suffix;
    return Lattice::InvalidExportId;
  }
  if (target != Lattice::InvalidExportId)
    component = comp;
  return target;
}

Lattice::ParamResult
ExportsView::changeRange(Lattice::ExportId id,
                         const std::optional<Lattice::ParamRange> &range,
                         const std::optional<Lattice::Value> &value) const {
  if (!value || !value->is<std::string>() ||
      !value->require<std::string>().starts_with('&'))
    return nodeSystem_->exports.changeRange(id, range, value);
  const auto *entry = nodeSystem_->exports.get(id);
  if (!entry || entry->owner == Lattice::InvalidNodeId)
    return Lattice::reject(Lattice::ParamError::Link,
                           std::format("no export #{}", id));
  const std::string_view name{value->require<std::string>()};
  std::vector<std::string> candidates;
  int8_t component = -1;
  const auto to =
      findLinked(entry->owner, name.substr(1), candidates, component);
  if (!candidates.empty())
    return Lattice::reject(
        Lattice::ParamError::Link,
        std::format("'{}' is ambiguous: choose a path", name), 0, 0,
        std::move(candidates));
  if (to == Lattice::InvalidExportId)
    return Lattice::reject(Lattice::ParamError::Link,
                           std::format("no export '{}'", name));
  return nodeSystem_->exports.linkRange(id, to, name.substr(1), range,
                                        component);
}

std::string ExportsView::pathSegment(Lattice::NodeId id) const {
  const auto &node = nodeSystem_->registry.require(id);
  if (node.type() == Lattice::InvalidBlueprintId)
    return node.name;
  const auto type = nodeSystem_->blueprints.require(node.type()).shortName();
  return node.name.empty() ? type : std::format("{}:{}", type, node.name);
}

std::string ExportsView::path(Lattice::NodeId node) const {
  std::string result;
  for (; node != Lattice::InvalidNodeId &&
         nodeSystem_->registry.require(node).parent != Lattice::InvalidNodeId;
       node = nodeSystem_->registry.require(node).parent) {
    const auto &name = nodeSystem_->registry.require(node).name;
    result.insert(0, "/" + (name.empty() ? pathSegment(node) : name));
  }
  return result;
}

Lattice::ResolvedExport ExportsView::resolveOwner(Lattice::RoleId role,
                                                  Lattice::NodeId owner) const {
  if (owner == Lattice::InvalidNodeId)
    return {};

  const auto name = nodeSystem_->context.roleName(role);
  const Lattice::ExportId id = nodeSystem_->exports.find(owner, name);
  return id == Lattice::InvalidExportId ? Lattice::ResolvedExport{}
                                        : nodeSystem_->exports.resolve(id);
}
