#include <Lattice/kernel/PackagesView.hpp>
#include <Lattice/kernel/NodeSystem.hpp>
#include <Lattice/kernel/PackageManager.hpp>

#include <algorithm>

namespace Lattice {

PackageInfo PackagesView::buildInfo(const PackageCandidate& candidate) const {
    PackageInfo info;
    info.id = candidate.manifest.id;
    info.name = candidate.manifest.name;
    info.description = candidate.manifest.description;
    info.author = candidate.manifest.author;
    info.license = candidate.manifest.license;
    info.homepage = candidate.manifest.homepage;
    info.version = candidate.manifest.version;
    info.kernelApi = candidate.manifest.kernelApi;
    info.rootDir = candidate.path;
    info.hasLibrary = !candidate.libraryPath.empty();
    info.hasComposition = candidate.manifest.hasComposition;
    info.enabled = candidate.enabled;
    info.lifecycle = candidate.manifest.lifecycle;
    info.pendingRestart = (candidate.manifest.lifecycle == PackageLifecycle::RestartRequired) &&
                          (candidate.enabled != (candidate.status == LoadStatus::Loaded));
    info.status = candidate.status;
    info.diagnostic = candidate.diagnostic;
    info.dependencies = candidate.manifest.dependencies;
    info.implementations = candidate.manifest.providedImplementations;
    info.requiredBy = manager_ ? manager_->dependents(info.id, true) : std::vector<std::string>{};

    if (nodes_ && candidate.compositionBlueprint != InvalidBlueprintId) {
        for (NodeId nodeId = 0; nodeId < nodes_->registry.size(); ++nodeId) {
            const auto* node = nodes_->registry.get(nodeId);
            if (!node || node->state == NodeState::Retiring)
                continue;
            if (node->bp != candidate.compositionBlueprint)
                continue;

            PackageInstanceInfo instance;
            instance.node = nodeId;
            instance.name = node->name;
            instance.path = nodes_->ops.stringPath(nodeId);
            instance.host = (hostBranch_ != InvalidNodeId && nodeId == hostBranch_);

            const auto branchServices = nodes_->ops.services(nodeId);
            if (!branchServices.empty()) {
                instance.service = true;
                if (const auto* st = nodes_->ops.status(branchServices.front())) {
                    const auto snap = st->read();
                    instance.serviceState = snap.state;
                    instance.serviceDetail = snap.detail;
                }
            }
            info.instances.push_back(std::move(instance));
        }
    }

    return info;
}

std::vector<PackageInfo> PackagesView::list() const {
    std::vector<PackageInfo> result;
    if (!manager_)
        return result;

    for (const auto& id : manager_->ids())
        if (const auto* candidate = manager_->findCandidate(id))
            result.push_back(buildInfo(*candidate));

    return result;
}

std::optional<PackageInfo> PackagesView::info(std::string_view id) const {
    if (!manager_)
        return std::nullopt;
    const auto* candidate = manager_->findCandidate(id);
    if (!candidate)
        return std::nullopt;
    return buildInfo(*candidate);
}

std::vector<std::string> PackagesView::dependents(std::string_view id, bool activeOnly) const {
    if (!manager_)
        return {};
    return manager_->dependents(id, activeOnly);
}

Value PackagesView::toValue(const PackageInfo& info) {
    Object obj;
    obj.emplace("id", Value{info.id});
    obj.emplace("name", Value{info.name});
    obj.emplace("description", Value{info.description});
    obj.emplace("author", Value{info.author});
    obj.emplace("license", Value{info.license});
    obj.emplace("homepage", Value{info.homepage});
    obj.emplace("version", Value{info.version.str()});
    obj.emplace("kernelApi", Value{info.kernelApi.str()});
    obj.emplace("path", Value{info.rootDir.string()});
    obj.emplace("hasLibrary", Value{info.hasLibrary});
    obj.emplace("hasComposition", Value{info.hasComposition});
    obj.emplace("enabled", Value{info.enabled});
    obj.emplace("lifecycle", Value{std::string(packageLifecycleName(info.lifecycle))});
    obj.emplace("pendingRestart", Value{info.pendingRestart});
    obj.emplace("status", Value{std::string(loadStatusName(info.status))});
    obj.emplace("reason", Value{info.diagnostic.message});
    obj.emplace("diagnosticTarget", Value{info.diagnostic.target});

    Array deps;
    deps.reserve(info.dependencies.size());
    for (const auto& dep : info.dependencies) {
        Object entry;
        entry.emplace("id", Value{dep.id});
        entry.emplace("requirement", Value{dep.requirement.requirement});
        deps.push_back(Value{std::move(entry)});
    }
    obj.emplace("dependencies", Value{std::move(deps)});

    Array reqBy;
    reqBy.reserve(info.requiredBy.size());
    for (const auto& dep : info.requiredBy)
        reqBy.push_back(Value{dep});
    obj.emplace("requiredBy", Value{std::move(reqBy)});

    Array impls;
    impls.reserve(info.implementations.size());
    for (const auto& impl : info.implementations) {
        Object entry;
        entry.emplace("api", Value{impl.api});
        entry.emplace("name", Value{impl.name});
        impls.push_back(Value{std::move(entry)});
    }
    obj.emplace("implementations", Value{std::move(impls)});

    Array instances;
    instances.reserve(info.instances.size());
    for (const auto& inst : info.instances) {
        Object entry;
        entry.emplace("node", Value{static_cast<int64_t>(inst.node)});
        entry.emplace("name", Value{inst.name});
        entry.emplace("path", Value{inst.path});
        entry.emplace("service", Value{inst.service});
        entry.emplace("host", Value{inst.host});
        entry.emplace("serviceState", Value{std::string(Status::name(inst.serviceState))});
        entry.emplace("serviceDetail", Value{inst.serviceDetail});
        instances.push_back(Value{std::move(entry)});
    }
    obj.emplace("instances", Value{std::move(instances)});

    return Value{std::move(obj)};
}

} // namespace Lattice
