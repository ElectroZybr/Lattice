#pragma once

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/PackagesView.hpp>
#include <Lattice/kernel/Status.hpp>
#include <Lattice/kernel/Visibility.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

class NodeSystem;
class PackageManager;

/// Exposes PackageManager as a system node `Packages` with per-package
/// `Package:<id>` children. Because each package's `enabled` state is a normal
/// param, standard config/Serialization layers (base TOML -> user YAML
/// overrides -> TOML variant export) work with no extra persistence code.
class LT_API PackageHost {
public:
  using EnabledCallback = std::function<void(std::span<const std::string>)>;

  PackageHost(NodeSystem &nodes, PackageManager &manager, NodeId root,
              const NodeId *hostBranch = nullptr);
  ~PackageHost();

  PackageHost(const PackageHost &) = delete;
  PackageHost &operator=(const PackageHost &) = delete;

  NodeId node() const noexcept { return packagesNode_; }

  /// Called after one or more packages transition to Loaded through
  /// PackageHost.
  void onEnabled(EnabledCallback callback) { onEnabled_ = std::move(callback); }

  /// Synchronize child `Package:<id>` nodes and their statuses with
  /// PackageManager.
  void sync();

  PackagesView view() const;

private:
  struct PackagesRoot {};
  struct PackageEntry {
    std::string id;
    Status status;
    bool enabled = false;
  };

  NodeId protectedHost() const noexcept {
    return hostBranch_ ? *hostBranch_ : InvalidNodeId;
  }
  void ensurePackageNode(const std::string &id);
  void updatePackageStatus(const std::string &id);
  Value listValue() const;
  Value infoValue(std::string_view id) const;

  NodeSystem &nodes_;
  PackageManager &manager_;
  NodeId root_ = InvalidNodeId;
  const NodeId *hostBranch_ = nullptr;
  NodeId packagesNode_ = InvalidNodeId;
  BlueprintId entryType_ = InvalidBlueprintId;
  std::unordered_map<std::string, NodeId> entryNodes_;
  EnabledCallback onEnabled_;
};

} // namespace Lattice
