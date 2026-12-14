#include <Lattice/kernel/FileExports.hpp>
#include <Lattice/kernel/NodeSystem.hpp>
#include <Lattice/kernel/NodeViews.hpp>
#include <Lattice/kernel/PackageHost.hpp>
#include <Lattice/kernel/PackageManager.hpp>
#include <lattice-tools/Exception.hpp>
#include <lattice-tools/FileSet.hpp>

#include <algorithm>
#include <format>

namespace Lattice {

namespace {

using Error = Exception<PackageHost>;

std::filesystem::path packageSourcePath(const PackageCandidate &candidate) {
  return candidate.libraryPath.empty() ? candidate.path : candidate.libraryPath;
}

} // namespace

PackageHost::PackageHost(NodeSystem &nodes, PackageManager &manager,
                         NodeId root, const NodeId *hostBranch,
                         bool protectHost)
    : nodes_(nodes), manager_(manager), root_(root), hostBranch_(hostBranch),
      protectHost_(protectHost) {
  nodes_.packages = &manager_;

  ::NodeBuild rootBuild{root_, nodes_};
  auto set = rootBuild.emplace<FileSet>(
      "Packages",
      std::vector<std::string>{std::string(DynamicLibrary::extension())},
      [this](const std::filesystem::path &file, bool enabled) {
        return onToggle(file, enabled);
      },
      /*autoIndex=*/false);
  packagesNode_ = set.id();
  fileSet_ = set.get();
  nodes_.ops.bindStatus(packagesNode_, status_);

  ::NodeBuild build{packagesNode_, nodes_};
  build.action("list",
               [this](ActionContext &context) { context.emit(listValue()); });
  build.action<std::string>("info",
                            [this](ActionContext &context, std::string id) {
                              context.emit(infoValue(id));
                            },
                            {"id"});
  build.action<std::optional<std::string>>(
      "rescan",
      [this](ActionContext &context, std::optional<std::string> path) {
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
        result.emplace(
            "total", Value{static_cast<int64_t>(manager_.candidates().size())});
        context.emit(Value{std::move(result)});
      },
      {"path"});
  build.action<std::string, std::optional<bool>>(
      "enable",
      [this](std::string id, std::optional<bool> recursive) {
        std::vector<std::string> loaded;
        manager_.enable(id, recursive.value_or(false), &loaded);
        sync();
        if (!loaded.empty() && onEnabled_) {
          onEnabled_(loaded);
          sync();
        }
      },
      {"id", "recursive"});
  build.action<std::string, std::optional<bool>>(
      "disable",
      [this](std::string id, std::optional<bool> cascade) {
        manager_.unload(id, cascade.value_or(false), protectedHost());
        sync();
      },
      {"id", "cascade"});

  exportFileSet(set);
  nodes_.ops.onMaintain(packagesNode_, [this](void *) { sync(); });
  sync();
}

PackageHost::~PackageHost() {
  if (nodes_.registry.get(packagesNode_))
    nodes_.ops.destroyBranch(packagesNode_);
}

PackagesView PackageHost::view() const {
  return PackagesView{nodes_, &manager_, currentHost()};
}

Value PackageHost::listValue() const {
  Array result;
  const auto all = view().list();
  result.reserve(all.size());
  for (const auto &item : all)
    result.push_back(PackagesView::toValue(item));
  return Value{std::move(result)};
}

Value PackageHost::infoValue(std::string_view id) const {
  const auto found = view().info(id);
  if (!found)
    throw Error("Unknown package '{}'", id);
  return PackagesView::toValue(*found);
}

ParamResult PackageHost::onToggle(const std::filesystem::path &file,
                                  bool enabled) {
  std::string id;
  if (const auto pit = pathToId_.find(file); pit != pathToId_.end()) {
    id = pit->second;
  } else {
    for (const auto &candidateId : manager_.ids()) {
      const auto *candidate = manager_.findCandidate(candidateId);
      if (candidate && packageSourcePath(*candidate) == file) {
        id = candidateId;
        break;
      }
    }
  }
  if (id.empty())
    return reject(ParamError::Invalid, "Unknown package");

  try {
    if (enabled) {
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
  } catch (const std::exception &error) {
    return reject(ParamError::Invalid, error.what());
  }
}

void PackageHost::updateStatus() {
  size_t loaded = 0;
  size_t total = 0;
  std::string failedDetail;
  std::string pendingDetail;

  for (const auto &id : manager_.ids()) {
    const auto *candidate = manager_.findCandidate(id);
    if (!candidate)
      continue;
    ++total;
    if (candidate->manifest.lifecycle == PackageLifecycle::RestartRequired &&
        candidate->enabled != (candidate->status == LoadStatus::Loaded)) {
      if (pendingDetail.empty())
        pendingDetail = "restart required";
    }
    switch (candidate->status) {
    case LoadStatus::Loaded:
      ++loaded;
      break;
    case LoadStatus::Unloading:
      if (pendingDetail.empty())
        pendingDetail = "unloading";
      break;
    case LoadStatus::MissingDependency:
    case LoadStatus::IncompatibleVersion:
    case LoadStatus::DependencyCycle:
    case LoadStatus::Failed:
      if (failedDetail.empty()) {
        failedDetail =
            candidate->diagnostic.message.empty()
                ? std::format("{}: {}", id, loadStatusName(candidate->status))
                : std::format("{}: {}", id, candidate->diagnostic.message);
      }
      break;
    default:
      break;
    }
  }

  Status::State targetState = Status::State::Ready;
  std::string detail;
  if (!failedDetail.empty()) {
    targetState = Status::State::Failed;
    detail = std::move(failedDetail);
  } else if (!pendingDetail.empty()) {
    targetState = Status::State::Connecting;
    detail = std::move(pendingDetail);
  } else {
    detail = std::format("{}/{} loaded", loaded, total);
  }

  const auto current = status_.read();
  if (current.state != targetState || current.detail != detail)
    status_.set(targetState, detail);
}

void PackageHost::sync() {
  if (!nodes_.registry.get(packagesNode_) || !fileSet_)
    return;

  std::map<std::string, std::filesystem::path> sources;
  for (const auto &id : manager_.ids()) {
    if (const auto *candidate = manager_.findCandidate(id))
      sources.emplace(id, packageSourcePath(*candidate));
  }
  if (sources != lastSources_) {
    lastSources_ = sources;
    pathToId_.clear();
    for (const auto &[pkgId, src] : lastSources_)
      pathToId_.try_emplace(src, pkgId);
    fileSet_->setSources(std::move(sources));
  }
  for (const auto &id : manager_.ids()) {
    if (const auto *candidate = manager_.findCandidate(id))
      fileSet_->syncEnabled(id, candidate->enabled);
  }
  updateStatus();
}

} // namespace Lattice
