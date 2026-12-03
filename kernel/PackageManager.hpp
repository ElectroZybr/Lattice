#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/DLLoader.hpp>
#include <Lattice/kernel/PackageCandidate.hpp>
#include <Lattice/kernel/Visibility.hpp>

namespace Lattice {

struct PackageManifest;
class NodeSystem;

class LT_API PackageManager {
    static constexpr std::string_view tag = "PackageManager";
public:
    PackageManager(Blueprints& blueprints, DLLoader& dlLoader)
        : blueprints(blueprints), dlLoader(dlLoader) {}

    PackageManager(NodeSystem& nodes, DLLoader& dlLoader);

    /// Attach a live NodeSystem so hot-unloading retires branches and clears slots cleanly.
    void attach(NodeSystem& nodes) noexcept { nodes_ = &nodes; }

    uint16_t load(std::filesystem::path path);

    void scanDirectory(std::filesystem::path path);
    size_t discover(const std::filesystem::path& path);
    size_t rescan();

    void checkCandidates();
    uint16_t loadCandidates();

    /// Enable and load a package (and its disabled dependencies when `recursive` is true).
    bool enable(std::string_view id, bool recursive = false);

    /// Hot-unload a package: retire its branches/slots, unregister blueprints, and close its library.
    /// Returns true if unloaded immediately, false if waiting for retiring nodes in maintain().
    bool unload(std::string_view id, bool cascade = false, NodeId protectedHost = InvalidNodeId);
    bool disable(std::string_view id, bool cascade = false, NodeId protectedHost = InvalidNodeId) {
        return unload(id, cascade, protectedHost);
    }

    /// Complete pending unloads once their retiring branches have been collected.
    size_t finishUnloads();
    bool hasPendingUnloads() const noexcept;

    const PackageCandidate* findCandidate(std::string_view id) const;
    const std::unordered_map<std::string, PackageCandidate>& candidates() const noexcept { return candidates_; }
    std::vector<std::string> ids() const;
    /// Active (or all) packages depending on `id`, ordered leaves-first (safe unload order).
    std::vector<std::string> dependents(std::string_view id, bool activeOnly = true) const;
    const std::vector<PackageCandidate*>& queue() const { return loadQueue; }
    const std::vector<std::filesystem::path>& searchPaths() const noexcept { return searchPaths_; }

private:
    bool canLoad(const std::string& id);
    bool prepareLoad(const std::string& id);
    bool loadPackage(PackageCandidate* candidate);
    void collectEnableOrder(const std::string& id, bool recursive, std::vector<std::string>& order,
                            std::vector<std::string>& visiting);
    bool packageNodesGone(const PackageCandidate& candidate) const;
    void finalizeUnload(PackageCandidate& candidate);
    bool registerManifestDirectory(const std::filesystem::path& directory);
    bool registerLibraryFile(const std::filesystem::path& file);

    std::unordered_map<std::string, PackageCandidate> candidates_;
    std::vector<PackageCandidate*> loadQueue;
    std::vector<std::filesystem::path> searchPaths_;

    Blueprints& blueprints;
    DLLoader& dlLoader;
    NodeSystem* nodes_ = nullptr;
};

} // namespace Lattice
