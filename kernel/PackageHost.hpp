#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/PackagesView.hpp>
#include <Lattice/kernel/Status.hpp>
#include <Lattice/kernel/Visibility.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

class FileSet;
class NodeSystem;
class PackageManager;

/// Exposes PackageManager as a `FileSet` node `Packages` with per-package
/// `bool` params (`Packages/<id>`), read-only `paths`, actions and aggregated
/// status. Standard config/Serialization layers work with no extra code.
class LT_API PackageHost {
public:
  using EnabledCallback = std::function<void(std::span<const std::string>)>;

  PackageHost(NodeSystem &nodes, PackageManager &manager, NodeId root,
              const NodeId *hostBranch = nullptr, bool protectHost = false);
  ~PackageHost();

  PackageHost(const PackageHost &) = delete;
  PackageHost &operator=(const PackageHost &) = delete;

  NodeId node() const noexcept { return packagesNode_; }

  /// Called after one or more packages transition to Loaded through
  /// PackageHost.
  void onEnabled(EnabledCallback callback) { onEnabled_ = std::move(callback); }

  /// Synchronize `Packages` FileSet entries and aggregated status with
  /// PackageManager.
  void sync();

  PackagesView view() const;

private:
  NodeId currentHost() const noexcept {
    return hostBranch_ ? *hostBranch_ : InvalidNodeId;
  }
  NodeId protectedHost() const noexcept {
    return protectHost_ ? currentHost() : InvalidNodeId;
  }
  ParamResult onToggle(const std::filesystem::path &file, bool enabled);
  void updateStatus();
  Value listValue() const;
  Value infoValue(std::string_view id) const;

  NodeSystem &nodes_;
  PackageManager &manager_;
  NodeId root_ = InvalidNodeId;
  const NodeId *hostBranch_ = nullptr;
  bool protectHost_ = false;
  NodeId packagesNode_ = InvalidNodeId;
  FileSet *fileSet_ = nullptr;
  Status status_;
  std::map<std::string, std::filesystem::path> lastSources_;
  std::map<std::filesystem::path, std::string> pathToId_;
  EnabledCallback onEnabled_;
};

} // namespace Lattice
