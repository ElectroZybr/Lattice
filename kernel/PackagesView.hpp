#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/PackageCandidate.hpp>
#include <Lattice/kernel/Status.hpp>
#include <Lattice/kernel/Visibility.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

class NodeSystem;
class PackageManager;

struct PackageInstanceInfo {
    NodeId node = InvalidNodeId;
    std::string name;
    std::string path;
    bool service = false;
    bool host = false;
    Status::State serviceState = Status::State::Offline;
    std::string serviceDetail;
};

struct PackageInfo {
    std::string id;
    std::string name;
    std::string description;
    std::string author;
    std::string license;
    std::string homepage;
    Version version{};
    Version kernelApi{};
    std::filesystem::path rootDir;
    bool hasLibrary = false;
    bool hasComposition = false;
    bool enabled = false;
    PackageLifecycle lifecycle = PackageLifecycle::Hot;
    bool pendingRestart = false;
    LoadStatus status = LoadStatus::NonChecked;
    PackageDiagnostic diagnostic;
    std::vector<PackageRequirement> dependencies;
    std::vector<std::string> requiredBy;
    std::vector<ImplementationInfo> implementations;
    std::vector<PackageInstanceInfo> instances;
};

/// Read-only view of discovered packages, their dependencies, slot implementations and live branches.
class LT_API PackagesView {
public:
    PackagesView() = default;
    PackagesView(NodeSystem& nodes, PackageManager* manager, NodeId hostBranch = InvalidNodeId)
        : nodes_(&nodes), manager_(manager), hostBranch_(hostBranch) {}

    bool exists() const noexcept { return manager_ != nullptr; }
    explicit operator bool() const noexcept { return exists(); }

    std::vector<PackageInfo> list() const;
    std::optional<PackageInfo> info(std::string_view id) const;
    std::vector<std::string> dependents(std::string_view id, bool activeOnly = true) const;

    static Value toValue(const PackageInfo& info);

private:
    PackageInfo buildInfo(const PackageCandidate& candidate) const;

    NodeSystem* nodes_ = nullptr;
    PackageManager* manager_ = nullptr;
    NodeId hostBranch_ = InvalidNodeId;
};

} // namespace Lattice
