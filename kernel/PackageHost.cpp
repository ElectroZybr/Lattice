#include <Lattice/kernel/PackageHost.hpp>
#include <Lattice/kernel/NodeSystem.hpp>
#include <Lattice/kernel/NodeViews.hpp>
#include <Lattice/kernel/ObjectBlueprint.hpp>
#include <Lattice/kernel/PackageManager.hpp>
#include <lattice-logger/Logger.hpp>
#include <lattice-tools/Exception.hpp>

#include <algorithm>
#include <format>

namespace Lattice {

namespace {

using Error = Exception<PackageHost>;

template<class T, class... Args>
NodeId emplacePlain(NodeSystem& nodes, NodeId parent, std::string_view typeName, std::string_view instance,
                    Args&&... args) {
    const BlueprintId type = [&] {
        if (const BlueprintId existing = nodes.blueprints.find(typeName); existing != InvalidBlueprintId)
            return existing;
        return detail::ensureObject<T>(nodes.blueprints, typeName);
    }();
    auto arguments = std::forward_as_tuple(std::forward<Args>(args)...);
    struct Context {
        decltype(arguments)& values;
    } ctx{arguments};
    return nodes.factory.emplace(
        parent, type, instance,
        [](void* storage, NodeId, void* opaque) {
            auto& context = *static_cast<Context*>(opaque);
            std::apply([&](auto&&... values) {
                std::construct_at(static_cast<T*>(storage), std::forward<decltype(values)>(values)...);
            }, std::move(context.values));
        },
        &ctx, detail::objectOps<T>(), /*candidate=*/false);
}

void addLocalExportRole(NodeSystem& nodes, NodeId owner, std::string_view name) {
    const auto scope = nodes.context.createScope(owner);
    nodes.context.addCandidate(scope, nodes.context.role(name), owner);
}

} // namespace

PackageHost::PackageHost(NodeSystem& nodes, PackageManager& manager, NodeId root, const NodeId* hostBranch)
    : nodes_(nodes), manager_(manager), root_(root), hostBranch_(hostBranch) {
    nodes_.packages = &manager_;
    packagesNode_ = emplacePlain<PackagesRoot>(nodes_, root_, "Packages", "");

    ::NodeBuild build{packagesNode_, nodes_};
    build.action("list", [this](ActionContext& context) {
        context.emit(listValue());
    });
    build.action<std::string>("info", [this](ActionContext& context, std::string id) {
        context.emit(infoValue(id));
    }, {"id"});
    build.action<std::optional<std::string>>("rescan", [this](ActionContext& context, std::optional<std::string> path) {
        size_t added = 0;
        if (path && !path->empty()) {
            added = manager_.discover(*path);
            manager_.checkCandidates();
        } else {
            added = manager_.rescan();
        }
        sync();
        Object result;
        result.emplace("added", Value{static_cast<int64_t>(added)});
        result.emplace("total", Value{static_cast<int64_t>(manager_.candidates().size())});
        context.emit(Value{std::move(result)});
    }, {"path"});
    build.action<std::string, std::optional<bool>>("enable",
        [this](std::string id, std::optional<bool> recursive) {
            std::vector<std::string> loaded;
            manager_.enable(id, recursive.value_or(false), &loaded);
            sync();
            if (!loaded.empty() && onEnabled_) {
                onEnabled_(loaded);
                sync();
            }
        }, {"id", "recursive"});
    build.action<std::string, std::optional<bool>>("disable",
        [this](std::string id, std::optional<bool> cascade) {
            manager_.unload(id, cascade.value_or(false), protectedHost());
            sync();
        }, {"id", "cascade"});

    nodes_.ops.onMaintain(packagesNode_, [this](void*) { sync(); });
    sync();
}

PackageHost::~PackageHost() {
    if (nodes_.registry.get(packagesNode_))
        nodes_.ops.destroyBranch(packagesNode_);
}

PackagesView PackageHost::view() const {
    return PackagesView{nodes_, &manager_, protectedHost()};
}

Value PackageHost::listValue() const {
    Array result;
    const auto all = view().list();
    result.reserve(all.size());
    for (const auto& item : all)
        result.push_back(PackagesView::toValue(item));
    return Value{std::move(result)};
}

Value PackageHost::infoValue(std::string_view id) const {
    const auto found = view().info(id);
    if (!found)
        throw Error("Unknown package '{}'", id);
    return PackagesView::toValue(*found);
}

void PackageHost::ensurePackageNode(const std::string& id) {
    if (auto it = entryNodes_.find(id); it != entryNodes_.end() && nodes_.registry.get(it->second))
        return;

    const NodeId nodeId = emplacePlain<PackageEntry>(nodes_, packagesNode_, "Package", id, id);
    entryNodes_[id] = nodeId;
    if (entryType_ == InvalidBlueprintId)
        entryType_ = nodes_.blueprints.find("Package");

    auto* entry = static_cast<PackageEntry*>(nodes_.factory.resolve(nodeId, entryType_));
    nodes_.ops.bindStatus(nodeId, entry->status);

    nodes_.exports.accessor<bool>(
        nodeId, "enabled",
        [this, id] {
            const auto* candidate = manager_.findCandidate(id);
            return candidate ? candidate->enabled : false;
        },
        [this, id](const bool& value) -> ParamResult {
            try {
                if (value) {
                    std::vector<std::string> loaded;
                    manager_.enable(id, false, &loaded);
                    sync();
                    if (!loaded.empty() && onEnabled_) {
                        onEnabled_(loaded);
                        sync();
                    }
                } else {
                    manager_.unload(id, false, protectedHost());
                    sync();
                }
                return {};
            } catch (const std::exception& error) {
                return reject(ParamError::Invalid, error.what());
            }
        });
    addLocalExportRole(nodes_, nodeId, "enabled");

    ::NodeBuild build{nodeId, nodes_};
    build.action("info", [this, id](ActionContext& context) {
        context.emit(infoValue(id));
    });
}

void PackageHost::updatePackageStatus(const std::string& id) {
    auto it = entryNodes_.find(id);
    if (it == entryNodes_.end() || !nodes_.registry.get(it->second))
        return;

    const auto* candidate = manager_.findCandidate(id);
    if (!candidate)
        return;

    auto* entry = entryType_ != InvalidBlueprintId
        ? static_cast<PackageEntry*>(nodes_.factory.resolve(it->second, entryType_))
        : nullptr;
    if (!entry)
        return;

    Status::State targetState = Status::State::Offline;
    std::string detail;

    const bool pendingRestart =
        candidate->manifest.lifecycle == PackageLifecycle::RestartRequired &&
        candidate->enabled != (candidate->status == LoadStatus::Loaded);

    if (pendingRestart) {
        targetState = Status::State::Connecting;
        detail = "restart required";
    } else switch (candidate->status) {
        case LoadStatus::Loaded:
            targetState = Status::State::Ready;
            detail = "v" + candidate->manifest.version.str();
            break;
        case LoadStatus::Disabled:
        case LoadStatus::NonChecked:
        case LoadStatus::Valid:
        case LoadStatus::Queued:
            targetState = Status::State::Offline;
            detail = std::string(loadStatusName(candidate->status));
            break;
        case LoadStatus::Unloading:
            targetState = Status::State::Connecting;
            detail = "unloading";
            break;
        case LoadStatus::MissingDependency:
        case LoadStatus::IncompatibleVersion:
        case LoadStatus::DependencyCycle:
        case LoadStatus::Failed:
            targetState = Status::State::Failed;
            detail = candidate->diagnostic.message.empty()
                ? std::string(loadStatusName(candidate->status))
                : candidate->diagnostic.message;
            break;
    }

    const auto current = entry->status.read();
    if (current.state != targetState || current.detail != detail)
        entry->status.set(targetState, detail);
}

void PackageHost::sync() {
    if (!nodes_.registry.get(packagesNode_))
        return;

    for (const auto& id : manager_.ids()) {
        ensurePackageNode(id);
        updatePackageStatus(id);
    }
}

} // namespace Lattice
