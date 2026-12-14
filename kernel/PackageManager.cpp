#include <Lattice/kernel/NodeSystem.hpp>
#include <Lattice/kernel/PackageCandidate.hpp>
#include <Lattice/kernel/PackageManager.hpp>
#include <Lattice/kernel/Requirements.hpp>
#include <lattice-messages/Messages.hpp>
#include <lattice-tools/Exception.hpp>

#include <algorithm>
#include <cstddef>
#include <format>
#include <fstream>
#include <unordered_set>

namespace Lattice {

namespace {

using Error = Exception<PackageManager>;

// Package libraries: lib<Name>.so, not lib<Name>.tests.so / .bench.so.
bool packageLibrary(const std::filesystem::path &file) {
  return file.extension() == DynamicLibrary::extension() &&
         !file.stem().has_extension();
}

std::string_view trimView(std::string_view value) {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t' ||
                            value.front() == '\r' || value.front() == '\n'))
    value.remove_prefix(1);
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t' ||
                            value.back() == '\r' || value.back() == '\n'))
    value.remove_suffix(1);
  return value;
}

std::string_view stripComment(std::string_view line) {
  bool inSingle = false;
  bool inDouble = false;
  for (size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '\'' && !inDouble)
      inSingle = !inSingle;
    else if (line[i] == '"' && !inSingle && (i == 0 || line[i - 1] != '\\'))
      inDouble = !inDouble;
    else if (line[i] == '#' && !inSingle && !inDouble)
      return line.substr(0, i);
  }
  return line;
}

std::string unquote(std::string_view value) {
  value = trimView(value);
  if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') ||
                            (value.front() == '\'' && value.back() == '\''))) {
    value = value.substr(1, value.size() - 2);
  }
  return std::string(value);
}

std::string joined(const std::vector<std::string> &items) {
  std::string result;
  for (const auto &item : items) {
    if (!result.empty())
      result += ", ";
    result += item;
  }
  return result;
}

std::filesystem::path
resolveLibraryPath(const std::filesystem::path &directory,
                   const std::filesystem::path &declared) {
  if (declared.empty())
    return {};
  if (declared.is_absolute())
    return declared;

  const std::filesystem::path direct = directory / declared;
  if (std::filesystem::is_regular_file(direct))
    return direct;

  const std::string ext(DynamicLibrary::extension());
  const std::string name = declared.string();
  for (const std::filesystem::path &candidate :
       {directory / ("lib" + name + ext), directory / (name + ext)}) {
    if (std::filesystem::is_regular_file(candidate))
      return candidate;
  }
  return direct;
}

std::optional<PackageManifest>
parseManifestFile(const std::filesystem::path &file) {
  std::ifstream stream(file);
  if (!stream)
    return std::nullopt;

  PackageManifest manifest;
  manifest.fromManifestFile = true;
  std::string section;
  std::string raw;

  while (std::getline(stream, raw)) {
    const std::string_view line = trimView(stripComment(raw));
    if (line.empty())
      continue;

    if (line.front() == '[' && line.back() == ']') {
      section = std::string(trimView(line.substr(1, line.size() - 2)));
      continue;
    }

    const size_t eq = line.find('=');
    if (eq == std::string_view::npos)
      continue;

    const std::string key = unquote(line.substr(0, eq));
    const std::string_view rawVal = trimView(line.substr(eq + 1));
    const std::string val = unquote(rawVal);

    if (section.empty() || section == "package") {
      if (key == "id")
        manifest.id = val;
      else if (key == "name")
        manifest.name = val;
      else if (key == "description")
        manifest.description = val;
      else if (key == "author")
        manifest.author = val;
      else if (key == "license")
        manifest.license = val;
      else if (key == "homepage")
        manifest.homepage = val;
      else if (key == "version")
        manifest.version = VersionRange::parseVersion(val);
      else if (key == "kernel_api" || key == "kernelApi")
        manifest.kernelApi = VersionRange::parseVersion(val);
      else if (key == "library")
        manifest.libraryFile = val;
      else if (key == "lifecycle")
        manifest.lifecycle = (val == "restart" || val == "restart_required")
                                 ? PackageLifecycle::RestartRequired
                                 : PackageLifecycle::Hot;
      else if (key == "enabled") {
        manifest.defaultEnabled =
            (val != "false" && val != "0" && val != "off");
        manifest.explicitDisabled = !manifest.defaultEnabled;
      }
    } else if (section == "dependencies") {
      if (!key.empty())
        manifest.dependencies.push_back({key, VersionRange::parse(val)});
    }
  }

  if (manifest.id.empty()) {
    Message::error("PackageManager", "'{}' declares a package without id",
                   file.string());
    return std::nullopt;
  }
  if (manifest.name.empty())
    manifest.name = manifest.id;

  return manifest;
}

PackageManifest manifestOf(const Package &package, bool hasCompose) {
  PackageManifest manifest{
      .id = std::string(package.id),
      .name = std::string(package.name.empty() ? package.id : package.name),
      .description = std::string(package.description),
      .author = std::string(package.author),
      .license = std::string(package.license),
      .homepage = std::string(package.homepage),
      .version = package.version,
      .kernelApi = package.kernelApi,
      .lifecycle = package.lifecycle,
      .hasComposition = hasCompose};
  for (const auto &impl : package.implementations)
    manifest.providedImplementations.push_back(
        {std::string(impl.api), std::string(impl.name)});
  for (const auto &dependency : package.dependencyList()) {
    VersionRange range;
    range.min = dependency.min;
    range.max = dependency.before;
    range.requirement = dependency.before
                            ? std::format(">={} <{}", dependency.min.str(),
                                          dependency.before->str())
                            : std::format(">={}", dependency.min.str());
    manifest.dependencies.push_back(
        {std::string(dependency.id), std::move(range)});
  }
  return manifest;
}

bool ownsBlueprint(const PackageCandidate &candidate, BlueprintId id) {
  if (id == InvalidBlueprintId)
    return false;
  if (candidate.compositionBlueprint == id)
    return true;
  return std::ranges::find(candidate.implementationBlueprints, id) !=
         candidate.implementationBlueprints.end();
}

} // namespace

PackageManager::PackageManager(NodeSystem &nodes, DLLoader &dlLoader)
    : blueprints(nodes.blueprints), dlLoader(dlLoader), nodes_(&nodes) {}

uint16_t PackageManager::load(std::filesystem::path path) {
  scanDirectory(std::move(path));
  checkCandidates();
  return loadCandidates();
}

bool PackageManager::registerManifestDirectory(
    const std::filesystem::path &directory) {
  const std::filesystem::path manifestFile = directory / "package.toml";
  if (!std::filesystem::is_regular_file(manifestFile))
    return false;

  auto parsed = parseManifestFile(manifestFile);
  if (!parsed)
    return false;

  if (candidates_.contains(parsed->id))
    return false;

  PackageCandidate candidate;
  candidate.path = directory;
  candidate.libraryPath = resolveLibraryPath(directory, parsed->libraryFile);
  candidate.enabled = parsed->defaultEnabled;
  candidate.status =
      candidate.enabled ? LoadStatus::NonChecked : LoadStatus::Disabled;
  candidate.manifest = std::move(*parsed);

  const std::string id = candidate.manifest.id;
  const Version version = candidate.manifest.version;
  candidates_.emplace(id, std::move(candidate));
  Message::info(tag, "Found package manifest: {} v{}", id, version.str());
  return true;
}

bool PackageManager::registerLibraryFile(const std::filesystem::path &file) {
  // Probe metadata in a temporary handle so disabled or blocked packages do not
  // stay loaded.
  DynamicLibrary probe;
  if (!probe.open(file)) {
    Message::error(tag, "Failed to probe '{}': {}", file.string(),
                   probe.lastError());
    return false;
  }

  const auto *package = probe.symbol<const Package *>(packageSymbol);
  if (!package) {
    Message::warning(tag, "'{}' has no package metadata ({}); skipped",
                     file.string(), packageSymbol);
    return false;
  }
  if (package->id.empty()) {
    Message::error(tag, "'{}' declares a package without id", file.string());
    return false;
  }
  if (candidates_.contains(std::string(package->id)))
    return false;

  const bool hasCompose = probe.symbol<PackageComposeFn>("compose") != nullptr;
  PackageCandidate candidate;
  candidate.path = file.parent_path();
  candidate.libraryPath = file;
  candidate.manifest = manifestOf(*package, hasCompose);
  candidate.enabled = false;
  candidate.status = LoadStatus::Disabled;

  const std::string id = candidate.manifest.id;
  const Version version = candidate.manifest.version;
  candidates_.emplace(id, std::move(candidate));
  Message::info(tag, "Found package: {} v{}", id, version.str());
  return true;
}

size_t PackageManager::discover(const std::filesystem::path &path) {
  if (!std::filesystem::is_directory(path)) {
    Message::warning(tag, "Package directory '{}' does not exist",
                     path.string());
    return 0;
  }

  if (std::ranges::find(searchPaths_, path) == searchPaths_.end())
    searchPaths_.push_back(path);

  size_t added = 0;

  auto scanOneDir = [&](const std::filesystem::path &dir) {
    if (std::filesystem::is_regular_file(dir / "package.toml")) {
      if (registerManifestDirectory(dir))
        ++added;
      return;
    }
    std::vector<std::filesystem::path> files;
    for (const auto &entry : std::filesystem::directory_iterator(dir))
      if (entry.is_regular_file() && packageLibrary(entry.path()))
        files.push_back(entry.path());
    std::ranges::sort(files);
    for (const auto &file : files)
      if (registerLibraryFile(file))
        ++added;
  };

  scanOneDir(path);

  std::vector<std::filesystem::path> subdirs;
  for (const auto &entry : std::filesystem::directory_iterator(path))
    if (entry.is_directory())
      subdirs.push_back(entry.path());
  std::ranges::sort(subdirs);

  for (const auto &dir : subdirs)
    scanOneDir(dir);

  return added;
}

// A directory is a package itself or contains packages one level below.
void PackageManager::scanDirectory(std::filesystem::path path) {
  std::vector<std::string> known = ids();
  discover(path);
  for (const auto &id : ids()) {
    if (std::ranges::find(known, id) == known.end()) {
      const auto *candidate = findCandidate(id);
      if (candidate && !candidate->manifest.explicitDisabled)
        configureCandidate(id, true);
    }
  }
}

size_t PackageManager::rescan() {
  size_t added = 0;
  const auto paths = searchPaths_;
  for (const auto &dir : paths)
    added += discover(dir);

  // Re-evaluate previously blocked packages in case new dependencies appeared.
  for (auto &[id, package] : candidates_) {
    if (package.enabled && (package.status == LoadStatus::MissingDependency ||
                            package.status == LoadStatus::IncompatibleVersion ||
                            package.status == LoadStatus::DependencyCycle ||
                            package.status == LoadStatus::Failed)) {
      package.status = LoadStatus::NonChecked;
      package.diagnostic = {};
    }
  }
  checkCandidates();
  return added;
}

void PackageManager::checkCandidates() {
  std::vector<std::string> sorted = ids();
  for (const auto &id : sorted) {
    auto &package = candidates_.at(id);
    if (!package.enabled) {
      if (package.status != LoadStatus::Loaded &&
          package.status != LoadStatus::Unloading)
        package.status = LoadStatus::Disabled;
      continue;
    }
    if (canLoad(id))
      prepareLoad(id);
  }
}

bool PackageManager::canLoad(const std::string &id) {
  auto it = candidates_.find(id);
  if (it == candidates_.end()) {
    Message::error(tag, "PackageCandidate '{}' not found", id);
    return false;
  }

  PackageCandidate &package = it->second;

  if (package.status == LoadStatus::Valid ||
      package.status == LoadStatus::Loaded ||
      package.status == LoadStatus::Queued) {
    return true;
  }

  if (package.status == LoadStatus::Disabled || !package.enabled) {
    package.status = LoadStatus::Disabled;
    return false;
  }

  if (package.status == LoadStatus::Unloading)
    return false;

  if (package.status == LoadStatus::DependencyCycle) {
    Message::error(tag, "Circular dependency detected at '{}'", id);
    return false;
  }

  if (package.status != LoadStatus::NonChecked)
    return false;

  package.status = LoadStatus::DependencyCycle;
  package.diagnostic = {LoadStatus::DependencyCycle, id,
                        std::format("Circular dependency involving '{}'", id)};

  if (package.manifest.kernelApi.major != kernelApi.major ||
      package.manifest.kernelApi > kernelApi) {
    package.status = LoadStatus::IncompatibleVersion;
    package.diagnostic = {LoadStatus::IncompatibleVersion, "kernel",
                          std::format("Needs kernel API {}, host is {}",
                                      package.manifest.kernelApi.str(),
                                      kernelApi.str())};
    Message::error(tag, "Package '{}' {}", id, package.diagnostic.message);
    return false;
  }

  for (const auto &dep : package.manifest.dependencies) {
    auto depIt = candidates_.find(dep.id);
    if (depIt == candidates_.end()) {
      package.status = LoadStatus::MissingDependency;
      package.diagnostic = {LoadStatus::MissingDependency, dep.id,
                            std::format("Missing dependency '{}'", dep.id)};
      Message::error(tag, "Missing dependency '{}' for package '{}'", dep.id,
                     id);
      return false;
    }

    PackageCandidate &dependency = depIt->second;
    if (!dep.requirement.contains(dependency.manifest.version)) {
      package.status = LoadStatus::IncompatibleVersion;
      package.diagnostic = {LoadStatus::IncompatibleVersion, dep.id,
                            std::format("Requires '{}' {}, found v{}", dep.id,
                                        dep.requirement.requirement,
                                        dependency.manifest.version.str())};
      Message::error(tag, "Package '{}' {}", id, package.diagnostic.message);
      return false;
    }

    if (!dependency.enabled || dependency.status == LoadStatus::Disabled) {
      package.status = LoadStatus::MissingDependency;
      package.diagnostic = {LoadStatus::MissingDependency, dep.id,
                            std::format("Dependency '{}' is disabled", dep.id)};
      Message::error(tag, "Package '{}' requires disabled dependency '{}'", id,
                     dep.id);
      return false;
    }

    if (!canLoad(dep.id)) {
      package.status = dependency.status;
      package.diagnostic = {dependency.status, dep.id,
                            std::format("Dependency '{}' cannot be loaded: {}",
                                        dep.id, dependency.diagnostic.message)};
      Message::error(tag, "Dependency '{}' cannot be loaded for package '{}'",
                     dep.id, id);
      return false;
    }
  }

  package.status = LoadStatus::Valid;
  package.diagnostic = {};
  Message::ok(tag, "Dependency check passed: {}", id);
  return true;
}

bool PackageManager::prepareLoad(const std::string &id) {
  auto it = candidates_.find(id);
  if (it == candidates_.end())
    return false;

  PackageCandidate &package = it->second;

  if (package.status == LoadStatus::Queued ||
      package.status == LoadStatus::Loaded) {
    return true;
  }

  for (const auto &dep : package.manifest.dependencies) {
    if (!prepareLoad(dep.id))
      return false;
  }

  package.status = LoadStatus::Queued;
  loadQueue.push_back(&package);
  return true;
}

uint16_t PackageManager::loadCandidates() {
  uint16_t loadedPackages = 0;
  for (PackageCandidate *candidate : loadQueue) {
    if (candidate->status == LoadStatus::Loaded || !candidate->enabled)
      continue;
    bool dependenciesLoaded = true;
    std::string missingDep;
    for (const auto &dep : candidate->manifest.dependencies) {
      auto found = candidates_.find(dep.id);
      if (found == candidates_.end() ||
          found->second.status != LoadStatus::Loaded) {
        dependenciesLoaded = false;
        missingDep = dep.id;
        break;
      }
    }
    if (!dependenciesLoaded) {
      candidate->status = LoadStatus::Failed;
      candidate->diagnostic = {
          LoadStatus::Failed, missingDep,
          std::format("Dependency '{}' is not loaded", missingDep)};
      continue;
    }
    MessageScope scope(tag, "Loading '{}'", candidate->manifest.id);
    if (loadPackage(candidate)) {
      scope.finish("Loaded package '{}'", candidate->manifest.id);
      loadedPackages++;
    } else {
      scope.fail("failed to load package '{}'", candidate->manifest.id);
    }
  }
  if (!loadedPackages)
    Message::warning(tag, "No packages could be loaded");
  else
    Message::info(tag, "Loaded packages: {}", loadedPackages);
  return loadedPackages;
}

bool PackageManager::loadPackage(PackageCandidate *candidate) {
  // Data-only package (from package.toml without a native library).
  if (candidate->libraryPath.empty()) {
    if (!candidate->manifest.fromManifestFile) {
      candidate->status = LoadStatus::Failed;
      candidate->diagnostic = {
          LoadStatus::Failed, {}, "Package has no manifest or library"};
      return false;
    }
    candidate->status = LoadStatus::Loaded;
    candidate->diagnostic = {};
    return true;
  }

  if (!std::filesystem::is_regular_file(candidate->libraryPath)) {
    candidate->status = LoadStatus::Failed;
    candidate->diagnostic = {
        LoadStatus::Failed,
        {},
        std::format("Library '{}' not found", candidate->libraryPath.string())};
    Message::error(tag, "{}", candidate->diagnostic.message);
    return false;
  }

  DynamicLibrary *library = candidate->library;
  if (!library) {
    library = dlLoader.loadLibrary(candidate->libraryPath);
    if (!library) {
      candidate->status = LoadStatus::Failed;
      candidate->diagnostic = {LoadStatus::Failed,
                               {},
                               std::format("Failed to open library '{}'",
                                           candidate->libraryPath.string())};
      return false;
    }
    candidate->library = library;
  }

  auto closeOnFailure = [&] {
    if (candidate->library) {
      dlLoader.unload(candidate->library);
      candidate->library = nullptr;
    }
    candidate->manifest.implementations.clear();
  };

  const auto *package = library->symbol<const Package *>(packageSymbol);
  if (!package) {
    candidate->diagnostic = {LoadStatus::Failed,
                             {},
                             std::format("Missing '{}' metadata symbol in '{}'",
                                         packageSymbol,
                                         candidate->libraryPath.string())};
    Message::error(tag, "{}", candidate->diagnostic.message);
    candidate->status = LoadStatus::Failed;
    closeOnFailure();
    return false;
  }

  if (package->id != candidate->manifest.id) {
    candidate->diagnostic = {
        LoadStatus::Failed,
        {},
        std::format("Library id '{}' does not match manifest id '{}'",
                    package->id, candidate->manifest.id)};
    Message::error(tag, "{}", candidate->diagnostic.message);
    candidate->status = LoadStatus::Failed;
    closeOnFailure();
    return false;
  }

  const size_t depsBefore = compileDepSink().size();

  auto compose = library->symbol<PackageComposeFn>("compose");
  auto configure = library->symbol<PackageConfigureFn>("configure");
  if (!compose && package->implementations.empty()) {
    candidate->diagnostic = {LoadStatus::Failed,
                             {},
                             std::format("compose symbol not found in '{}'",
                                         candidate->libraryPath.string())};
    Message::error(tag, "{}", candidate->diagnostic.message);
    candidate->status = LoadStatus::Failed;
    closeOnFailure();
    return false;
  }

  if (candidate->manifest.description.empty() && !package->description.empty())
    candidate->manifest.description = std::string(package->description);
  if (candidate->manifest.author.empty() && !package->author.empty())
    candidate->manifest.author = std::string(package->author);
  if (candidate->manifest.license.empty() && !package->license.empty())
    candidate->manifest.license = std::string(package->license);
  if (candidate->manifest.homepage.empty() && !package->homepage.empty())
    candidate->manifest.homepage = std::string(package->homepage);

  if (package->lifecycle == PackageLifecycle::RestartRequired)
    candidate->manifest.lifecycle = PackageLifecycle::RestartRequired;

  candidate->manifest.hasComposition = (compose != nullptr);
  candidate->manifest.autoStart = package->autoStart;
  candidate->manifest.implementations.assign(package->implementations.begin(),
                                             package->implementations.end());
  candidate->manifest.providedImplementations.clear();
  for (const auto &impl : package->implementations)
    candidate->manifest.providedImplementations.push_back(
        {std::string(impl.api), std::string(impl.name)});

  auto snapshot = blueprints;
  BlueprintId registeredComp = InvalidBlueprintId;
  std::vector<BlueprintId> registeredImpls;

  try {
    if (compose)
      registeredComp =
          blueprints.addComposition(candidate->manifest.id, compose, configure);
    for (const auto &implementation : candidate->manifest.implementations)
      registeredImpls.push_back(
          blueprints.addImplementation(implementation, candidate->manifest.id));
  } catch (const std::exception &error) {
    blueprints = std::move(snapshot);
    candidate->diagnostic = {LoadStatus::Failed, {}, error.what()};
    Message::error(tag, "Registration failed for '{}': {}",
                   candidate->manifest.id, error.what());
    candidate->status = LoadStatus::Failed;
    closeOnFailure();
    return false;
  } catch (...) {
    blueprints = std::move(snapshot);
    candidate->diagnostic = {
        LoadStatus::Failed, {}, "Unknown registration failure"};
    candidate->status = LoadStatus::Failed;
    closeOnFailure();
    return false;
  }

  candidate->compositionBlueprint = registeredComp;
  candidate->implementationBlueprints = registeredImpls;

  PackageCatalog catalog{.packageId = candidate->manifest.id};
  const auto &sink = compileDepSink();
  catalog.deps.assign(sink.begin() + static_cast<std::ptrdiff_t>(depsBefore),
                      sink.end());
  if (registeredComp != InvalidBlueprintId)
    catalog.provided.push_back(registeredComp);
  for (BlueprintId id : registeredImpls)
    catalog.provided.push_back(id);

  removePackageCatalog(candidate->manifest.id);
  recordPackageCatalog(std::move(catalog));

  candidate->status = LoadStatus::Loaded;
  candidate->diagnostic = {};
  return true;
}

void PackageManager::collectEnableOrder(const std::string &id, bool recursive,
                                        std::vector<std::string> &order,
                                        std::vector<std::string> &visiting) {
  auto it = candidates_.find(id);
  if (it == candidates_.end())
    throw Error("Unknown package '{}'", id);

  if (std::ranges::find(order, id) != order.end())
    return;

  if (std::ranges::find(visiting, id) != visiting.end())
    throw Error("Circular dependency involving '{}'", id);

  const PackageCandidate &package = it->second;
  if (package.status == LoadStatus::Loaded)
    return;

  if (package.status == LoadStatus::Unloading)
    throw Error(
        "Package '{}' is still unloading; wait for maintain() to complete", id);

  if (package.manifest.kernelApi.major != kernelApi.major ||
      package.manifest.kernelApi > kernelApi) {
    throw Error("Package '{}' needs kernel API {}, host is {}", id,
                package.manifest.kernelApi.str(), kernelApi.str());
  }

  visiting.push_back(id);
  std::vector<std::string> disabledDeps;
  for (const auto &dep : package.manifest.dependencies) {
    auto depIt = candidates_.find(dep.id);
    if (depIt == candidates_.end()) {
      visiting.pop_back();
      throw Error("Package '{}' requires missing dependency '{}'", id, dep.id);
    }
    if (!dep.requirement.contains(depIt->second.manifest.version)) {
      visiting.pop_back();
      throw Error("Package '{}' requires '{}' {}, found v{}", id, dep.id,
                  dep.requirement.requirement,
                  depIt->second.manifest.version.str());
    }
    if (depIt->second.status != LoadStatus::Loaded) {
      if (!recursive) {
        disabledDeps.push_back(dep.id);
        continue;
      }
      collectEnableOrder(dep.id, true, order, visiting);
    }
  }
  visiting.pop_back();

  if (!disabledDeps.empty())
    throw Error("Cannot enable '{}': dependencies are not active: {}", id,
                joined(disabledDeps));

  order.push_back(id);
}

bool PackageManager::enable(std::string_view id, bool recursive,
                            std::vector<std::string> *loaded) {
  return enableInternal(id, recursive, false, loaded);
}

bool PackageManager::loadStartup(std::string_view id,
                                 std::vector<std::string> *loaded) {
  return enableInternal(id, true, true, loaded);
}

void PackageManager::configureCandidate(std::string_view id, bool enabled) {
  const std::string key(id);
  auto it = candidates_.find(key);
  if (it == candidates_.end())
    throw Error("Unknown package '{}'", id);

  PackageCandidate &candidate = it->second;
  if (candidate.status == LoadStatus::Loaded) {
    if (!enabled)
      unload(id);
    else
      candidate.enabled = true;
    return;
  }

  candidate.enabled = enabled;
  candidate.diagnostic = {};
  if (!enabled) {
    candidate.status = LoadStatus::Disabled;
    std::erase(loadQueue, &candidate);
  } else if (candidate.status == LoadStatus::Disabled) {
    candidate.status = LoadStatus::NonChecked;
  }
}

bool PackageManager::enableInternal(std::string_view id, bool recursive,
                                    bool allowRestartRequired,
                                    std::vector<std::string> *loaded) {
  const std::string key(id);
  auto it = candidates_.find(key);
  if (it == candidates_.end())
    throw Error("Unknown package '{}'", id);

  if (it->second.status == LoadStatus::Loaded) {
    it->second.enabled = true;
    return true;
  }

  if (!allowRestartRequired &&
      it->second.manifest.lifecycle == PackageLifecycle::RestartRequired) {
    it->second.enabled = true;
    Message::info(tag, "Package '{}' will be enabled after restart", key);
    return true;
  }

  std::vector<std::string> order;
  std::vector<std::string> visiting;
  collectEnableOrder(key, recursive, order, visiting);

  if (!allowRestartRequired) {
    for (const auto &nextId : order) {
      if (candidates_.at(nextId).manifest.lifecycle ==
          PackageLifecycle::RestartRequired)
        throw Error("Cannot enable '{}': dependency '{}' requires a restart",
                    id, nextId);
    }
  }

  for (const auto &nextId : order) {
    auto &candidate = candidates_.at(nextId);
    candidate.enabled = true;
    candidate.status = LoadStatus::Queued;
    if (std::ranges::find(loadQueue, &candidate) == loadQueue.end())
      loadQueue.push_back(&candidate);
    if (!loadPackage(&candidate)) {
      std::erase(loadQueue, &candidate);
      throw Error("Failed to load package '{}': {}", nextId,
                  candidate.diagnostic.message);
    }
    Message::info(tag, "Loaded package '{}'", nextId);
    if (loaded)
      loaded->push_back(nextId);
  }
  return true;
}

std::vector<std::string> PackageManager::dependents(std::string_view id,
                                                    bool activeOnly) const {
  const std::string target(id);
  std::vector<std::string> order;
  std::unordered_set<std::string> visited;

  const auto sorted = ids();
  auto visit = [&](auto &&self, const std::string &current) -> void {
    if (!visited.insert(current).second)
      return;
    for (const auto &name : sorted) {
      const auto &candidate = candidates_.at(name);
      if (activeOnly && candidate.status != LoadStatus::Loaded &&
          candidate.status != LoadStatus::Queued)
        continue;
      const bool depends = std::ranges::any_of(
          candidate.manifest.dependencies,
          [&](const PackageRequirement &req) { return req.id == current; });
      if (depends)
        self(self, name);
    }
    if (current != target)
      order.push_back(current);
  };

  visit(visit, target);
  // Post-order of reverse edges puts leaves (deepest dependents) first — exact
  // unload order.
  return order;
}

bool PackageManager::unload(std::string_view id, bool cascade,
                            NodeId protectedHost, bool closeLibrary) {
  const std::string key(id);
  auto it = candidates_.find(key);
  if (it == candidates_.end())
    throw Error("Unknown package '{}'", id);

  PackageCandidate &rootCandidate = it->second;
  if (rootCandidate.manifest.lifecycle == PackageLifecycle::RestartRequired) {
    if (closeLibrary)
      throw Error("Cannot unload library of '{}': package requires a restart",
                  id);
    rootCandidate.enabled = false;
    if (rootCandidate.status == LoadStatus::Loaded)
      Message::info(tag, "Package '{}' will be disabled after restart", key);
    return true;
  }
  if (rootCandidate.status == LoadStatus::Disabled) {
    rootCandidate.enabled = false;
    if (closeLibrary && rootCandidate.library) {
      rootCandidate.closeLibraryOnUnload = true;
      finalizeUnload(rootCandidate);
    }
    return true;
  }
  if (rootCandidate.status == LoadStatus::Unloading) {
    if (closeLibrary)
      rootCandidate.closeLibraryOnUnload = true;
    finishUnloads();
    return rootCandidate.status == LoadStatus::Disabled;
  }
  if (rootCandidate.status != LoadStatus::Loaded) {
    rootCandidate.enabled = false;
    rootCandidate.status = LoadStatus::Disabled;
    rootCandidate.diagnostic = {};
    std::erase(loadQueue, &rootCandidate);
    return true;
  }

  const auto activeDeps = dependents(id, true);
  if (!activeDeps.empty() && !cascade)
    throw Error("Cannot unload package '{}': required by {}", id,
                joined(activeDeps));

  std::vector<std::string> order = activeDeps;
  order.push_back(key);

  if (nodes_) {
    std::vector<NodeId> branchesToRetire;
    std::vector<std::pair<std::string, NodeId>> slotsToClear;

    auto ownerPackage = [&](const Node &node) -> std::string {
      for (const auto &[candId, cand] : candidates_) {
        if (cand.status != LoadStatus::Loaded)
          continue;
        if (ownsBlueprint(cand, node.bp) || ownsBlueprint(cand, node.choice) ||
            ownsBlueprint(cand, node.object.bp))
          return candId;
      }
      return {};
    };

    for (;;) {
      std::unordered_set<BlueprintId> removingBlueprints;
      for (const auto &pkgId : order) {
        const auto &pkg = candidates_.at(pkgId);
        if (pkg.compositionBlueprint != InvalidBlueprintId)
          removingBlueprints.insert(pkg.compositionBlueprint);
        for (BlueprintId bp : pkg.implementationBlueprints)
          removingBlueprints.insert(bp);
      }

      branchesToRetire.clear();
      slotsToClear.clear();

      for (NodeId nodeId = 0; nodeId < nodes_->registry.size(); ++nodeId) {
        const auto *node = nodes_->registry.get(nodeId);
        if (!node)
          continue;
        if (node->kind == NodeKind::Slot &&
            removingBlueprints.contains(node->choice)) {
          for (const auto &pkgId : order)
            if (ownsBlueprint(candidates_.at(pkgId), node->choice))
              slotsToClear.emplace_back(pkgId, nodeId);
        } else if (removingBlueprints.contains(node->bp) ||
                   removingBlueprints.contains(node->choice) ||
                   removingBlueprints.contains(node->object.bp)) {
          branchesToRetire.push_back(nodeId);
        }
      }

      // Collect every node that NodeDependencies would also remove so foreign
      // branches are never dropped silently.
      std::unordered_set<NodeId> closureNodes;
      auto recordClosure = [&](NodeId target) {
        for (NodeId n : nodes_->ops.collectRemovalClosure(target))
          closureNodes.insert(n);
      };
      for (NodeId branch : branchesToRetire)
        recordClosure(branch);
      for (const auto &[pkgId, slotId] : slotsToClear) {
        const auto recordSlotDeps = [&](NodeId target) {
          for (NodeId dependent : nodes_->dependencies.dependents(target))
            if (!nodes_->ops.isUnder(dependent, slotId))
              recordClosure(dependent);
        };
        recordSlotDeps(slotId);
        for (NodeId child : nodes_->ops.collectTree(slotId))
          recordSlotDeps(child);
      }

      if (protectedHost != InvalidNodeId &&
          nodes_->registry.get(protectedHost) &&
          closureNodes.contains(protectedHost))
        throw Error("Cannot unload package '{}': it owns or serves the active "
                    "host service",
                    id);

      std::vector<std::string> extraPackages;
      for (NodeId nodeId : closureNodes) {
        const auto *node = nodes_->registry.get(nodeId);
        if (!node)
          continue;
        const std::string owner = ownerPackage(*node);
        if (owner.empty())
          continue;
        if (std::ranges::find(order, owner) != order.end())
          continue;
        if (std::ranges::find(extraPackages, owner) == extraPackages.end())
          extraPackages.push_back(owner);
      }

      if (extraPackages.empty())
        break;

      std::ranges::sort(extraPackages);
      if (!cascade)
        throw Error(
            "Cannot unload package '{}': live branches of {} depend on it", id,
            joined(extraPackages));

      std::vector<std::string> prepend;
      for (const auto &extra : extraPackages) {
        for (const auto &dep : dependents(extra, true))
          if (std::ranges::find(order, dep) == order.end() &&
              std::ranges::find(prepend, dep) == prepend.end())
            prepend.push_back(dep);
        if (std::ranges::find(order, extra) == order.end() &&
            std::ranges::find(prepend, extra) == prepend.end())
          prepend.push_back(extra);
      }
      order.insert(order.begin(), prepend.begin(), prepend.end());
    }

    for (const auto &pkgId : order) {
      if (candidates_.at(pkgId).manifest.lifecycle ==
          PackageLifecycle::RestartRequired)
        throw Error("Cannot unload package '{}': dependent package '{}' "
                    "requires a restart",
                    id, pkgId);
    }

    // Mark packages unloading before triggering user retire hooks.
    for (const auto &pkgId : order) {
      auto &pkg = candidates_.at(pkgId);
      pkg.enabled = false;
      pkg.status = LoadStatus::Unloading;
      pkg.closeLibraryOnUnload = pkg.closeLibraryOnUnload || closeLibrary;
      pkg.retiringSlots.clear();
      std::erase(loadQueue, &pkg);
    }

    // Retire slots holding implementations from the unloading packages.
    for (const auto &[pkgId, slotId] : slotsToClear) {
      const auto *slotNode = nodes_->registry.get(slotId);
      if (!slotNode || slotNode->state == NodeState::Retiring)
        continue;

      const auto subtree = nodes_->ops.collectTree(slotId);
      std::vector<NodeId> slotDeps;
      const auto addExternalDeps = [&](NodeId target) {
        for (NodeId dep : nodes_->dependencies.dependents(target))
          if (!nodes_->ops.isUnder(dep, slotId) &&
              std::ranges::find(slotDeps, dep) == slotDeps.end())
            slotDeps.push_back(dep);
      };
      addExternalDeps(slotId);
      for (NodeId child : subtree)
        addExternalDeps(child);
      bool slotOwnerRetired = false;
      for (NodeId dep : slotDeps) {
        if (nodes_->ops.isUnder(slotId, dep))
          slotOwnerRetired = true;
        nodes_->ops.retireBranch(dep);
      }

      const auto *afterDeps = nodes_->registry.get(slotId);
      if (!afterDeps || afterDeps->state == NodeState::Retiring ||
          slotOwnerRetired)
        continue;

      nodes_->registry.require(slotId).object.building = true;
      nodes_->exports.remove(slotId);
      if (const auto scope = nodes_->context.findScope(slotId);
          scope != InvalidContextScopeId)
        nodes_->context.destroyScope(scope);
      for (auto it = subtree.rbegin(); it != subtree.rend(); ++it) {
        if (!nodes_->registry.get(*it))
          continue;
        nodes_->context.removeTarget(*it);
        nodes_->exports.remove(*it);
        nodes_->choices.onNodeRemoved(*it);
        nodes_->ops.retireObject(*it);
      }
      nodes_->ops.retireObject(slotId);
      candidates_.at(pkgId).retiringSlots.push_back(slotId);
    }

    // Retire all branches composed by or built from the unloading packages.
    for (NodeId branch : branchesToRetire) {
      if (nodes_->registry.get(branch))
        nodes_->ops.retireBranch(branch);
    }
  } else {
    for (const auto &pkgId : order) {
      if (candidates_.at(pkgId).manifest.lifecycle ==
          PackageLifecycle::RestartRequired)
        throw Error("Cannot unload package '{}': dependent package '{}' "
                    "requires a restart",
                    id, pkgId);
    }
    for (const auto &pkgId : order) {
      auto &pkg = candidates_.at(pkgId);
      pkg.enabled = false;
      pkg.status = LoadStatus::Unloading;
      pkg.closeLibraryOnUnload = pkg.closeLibraryOnUnload || closeLibrary;
      std::erase(loadQueue, &pkg);
    }
  }

  finishUnloads();
  return candidates_.at(key).status == LoadStatus::Disabled;
}

bool PackageManager::packageNodesGone(const PackageCandidate &candidate) const {
  if (!nodes_)
    return true;

  // Wait for any dependent packages that are still unloading.
  for (const auto &depId : dependents(candidate.manifest.id, false)) {
    const auto &dep = candidates_.at(depId);
    if (dep.status == LoadStatus::Unloading || dep.status == LoadStatus::Loaded)
      return false;
  }

  for (NodeId slotId : candidate.retiringSlots) {
    const auto *slot = nodes_->registry.get(slotId);
    if (!slot)
      continue;
    const auto hasExternalDep = [&](NodeId target) {
      for (NodeId dep : nodes_->dependencies.dependents(target))
        if (!nodes_->ops.isUnder(dep, slotId))
          return true;
      return false;
    };
    if (hasExternalDep(slotId))
      return false;
    if (!nodes_->ops.retireObject(slotId))
      return false;
    for (NodeId child : nodes_->ops.collectTree(slotId)) {
      if (hasExternalDep(child))
        return false;
      if (!nodes_->ops.retireObject(child))
        return false;
    }
  }

  for (NodeId nodeId = 0; nodeId < nodes_->registry.size(); ++nodeId) {
    const auto *node = nodes_->registry.get(nodeId);
    if (!node)
      continue;
    if (node->kind == NodeKind::Slot &&
        ownsBlueprint(candidate, node->choice)) {
      if (std::ranges::find(candidate.retiringSlots, nodeId) !=
          candidate.retiringSlots.end())
        continue;
      return false;
    }
    if (ownsBlueprint(candidate, node->bp) ||
        ownsBlueprint(candidate, node->choice) ||
        ownsBlueprint(candidate, node->object.bp))
      return false;
  }

  return true;
}

void PackageManager::finalizeUnload(PackageCandidate &candidate) {
  if (nodes_) {
    for (NodeId slotId : candidate.retiringSlots) {
      const auto *slot = nodes_->registry.get(slotId);
      if (!slot || slot->kind != NodeKind::Slot)
        continue;
      nodes_->ops.clearContents(slotId);
      nodes_->dependencies.clearDependencies(slotId);
      nodes_->exports.remove(slotId);
      if (const auto scope = nodes_->context.findScope(slotId);
          scope != InvalidContextScopeId)
        nodes_->context.destroyScope(scope);
    }
    candidate.retiringSlots.clear();
  }

  const auto removeBp = [&](BlueprintId bp) {
    if (bp == InvalidBlueprintId)
      return;
    if (nodes_)
      nodes_->choices.onBlueprintRemoved(bp);
    blueprints.remove(bp);
  };

  for (BlueprintId impl : candidate.implementationBlueprints)
    removeBp(impl);
  candidate.implementationBlueprints.clear();

  removeBp(candidate.compositionBlueprint);
  candidate.compositionBlueprint = InvalidBlueprintId;

  removePackageCatalog(candidate.manifest.id);

  // Only close the shared library when explicitly requested (e.g., plugin
  // removal/replacement). Regular disable keeps the library mapped to avoid
  // dangling C++ vtables/callbacks/RTTI.
  const bool closedLibrary =
      candidate.closeLibraryOnUnload && candidate.library != nullptr;
  if (closedLibrary) {
    if (nodes_) {
      std::unordered_set<BlueprintId> liveTypes;
      for (NodeId nodeId = 0; nodeId < nodes_->registry.size(); ++nodeId) {
        const auto *node = nodes_->registry.get(nodeId);
        if (!node)
          continue;
        if (node->bp != InvalidBlueprintId)
          liveTypes.insert(node->bp);
        if (node->object.bp != InvalidBlueprintId)
          liveTypes.insert(node->object.bp);
      }
      for (BlueprintId bpId = 0; bpId < blueprints.size(); ++bpId) {
        const auto *bp = blueprints.get(bpId);
        if (!bp || bp->meta.compose || bp->meta.composeSlot ||
            !bp->meta.allocate)
          continue;
        if (!liveTypes.contains(bpId))
          blueprints.clearStorage(bpId);
      }
    }

    dlLoader.unload(candidate.library);
    candidate.library = nullptr;
  }
  candidate.closeLibraryOnUnload = false;

  candidate.manifest.implementations.clear();

  candidate.status = LoadStatus::Disabled;
  candidate.diagnostic = {};
  Message::info(tag, "{} package '{}'", closedLibrary ? "Unloaded" : "Disabled",
                candidate.manifest.id);
}

size_t PackageManager::finishUnloads() {
  // Never dlclose while an object's onMaintain is on the call stack.
  if (nodes_ && nodes_->ops.maintainingObjects())
    return 0;

  if (nodes_)
    nodes_->ops.collectRetired();

  size_t finished = 0;
  bool progress = true;
  while (progress) {
    progress = false;
    for (const auto &id : ids()) {
      auto &candidate = candidates_.at(id);
      if (candidate.status != LoadStatus::Unloading)
        continue;
      if (!packageNodesGone(candidate))
        continue;
      finalizeUnload(candidate);
      ++finished;
      progress = true;
    }
  }
  return finished;
}

bool PackageManager::hasPendingUnloads() const noexcept {
  for (const auto &[id, candidate] : candidates_)
    if (candidate.status == LoadStatus::Unloading)
      return true;
  return false;
}

const PackageCandidate *
PackageManager::findCandidate(std::string_view id) const {
  auto it = candidates_.find(std::string(id));
  if (it == candidates_.end())
    return nullptr;
  return &it->second;
}

std::vector<std::string> PackageManager::ids() const {
  std::vector<std::string> result;
  result.reserve(candidates_.size());
  for (const auto &[id, candidate] : candidates_)
    result.push_back(id);
  std::ranges::sort(result);
  return result;
}

} // namespace Lattice
