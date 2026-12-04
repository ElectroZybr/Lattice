#pragma once

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <Lattice/kernel/Blueprints.hpp>
#include <Lattice/kernel/DynamicLibrary.hpp>
#include <Lattice/kernel/Package.hpp>

namespace Lattice {

struct VersionRange {
    std::optional<Version> min;
    std::optional<Version> max;
    std::string requirement;

    bool contains(const Version& version) const {
        if (min && version < *min)
            return false;

        if (max && version >= *max)
            return false;

        return true;
    }

    static Version parseVersion(std::string_view str) {
        Version version{};
        const char* it = str.data();
        const char* const end = it + str.size();
        for (uint8_t* part : {&version.major, &version.minor, &version.patch}) {
            const auto [next, error] = std::from_chars(it, end, *part);
            if (error != std::errc{} || next == end || *next != '.')
                break;
            it = next + 1;
        }

        return version;
    }

    static VersionRange parse(std::string_view str) {
        VersionRange range;

        const auto trim = [](std::string_view value) -> std::string_view {
            while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
                value.remove_prefix(1);
            while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
                value.remove_suffix(1);
            return value;
        };

        str = trim(str);
        range.requirement = std::string(str);
        if (str.empty() || str == "*")
            return range;

        size_t pos = 0;
        while (pos < str.size()) {
            while (pos < str.size() && (str[pos] == ' ' || str[pos] == '\t' || str[pos] == ','))
                ++pos;
            if (pos >= str.size())
                break;

            size_t end = pos;
            while (end < str.size() && str[end] != ' ' && str[end] != '\t' && str[end] != ',')
                ++end;

            const std::string_view token = str.substr(pos, end - pos);
            pos = end;

            if (token.starts_with(">=")) {
                range.min = parseVersion(token.substr(2));
            } else if (token.starts_with("<")) {
                range.max = parseVersion(token.substr(1));
            } else {
                const Version v = parseVersion(token);
                range.min = v;

                Version next = v;
                next.patch++;
                range.max = next;
            }
        }

        return range;
    }
};

struct PackageRequirement {
    std::string id;
    VersionRange requirement;
};

struct ImplementationInfo {
    std::string api;
    std::string name;
};

struct PackageManifest {
    std::string id;
    std::string name;
    std::string description;
    std::string author;
    std::string license;
    std::string homepage;
    Version version{};
    Version kernelApi = Lattice::kernelApi;

    std::vector<PackageRequirement> dependencies;
    /// Owned names of slot implementations (valid even when no library is loaded).
    std::vector<ImplementationInfo> providedImplementations;
    /// Live callbacks from a loaded library; cleared on unload.
    std::vector<Implementation> implementations;

    /// Library file name or relative path declared in package.toml (empty for data-only packages).
    std::filesystem::path libraryFile;
    PackageLifecycle lifecycle = PackageLifecycle::Hot;
    bool hasComposition = false;
    bool defaultEnabled = true;
    bool fromManifestFile = false;
};

enum class LoadStatus {
    NonChecked,
    // dependency check
    Valid,
    MissingDependency,
    IncompatibleVersion,
    DependencyCycle,
    // loading
    Queued,
    Loaded,
    Failed,
    // package management
    Disabled,
    Unloading
};

inline constexpr std::string_view loadStatusName(LoadStatus status) noexcept {
    switch (status) {
        case LoadStatus::NonChecked: return "non_checked";
        case LoadStatus::Valid: return "valid";
        case LoadStatus::MissingDependency: return "missing_dependency";
        case LoadStatus::IncompatibleVersion: return "incompatible_version";
        case LoadStatus::DependencyCycle: return "dependency_cycle";
        case LoadStatus::Queued: return "queued";
        case LoadStatus::Loaded: return "loaded";
        case LoadStatus::Failed: return "failed";
        case LoadStatus::Disabled: return "disabled";
        case LoadStatus::Unloading: return "unloading";
    }
    return "unknown";
}

struct PackageDiagnostic {
    LoadStatus code = LoadStatus::NonChecked;
    std::string target;
    std::string message;
};

using PackageComposeFn = void(*)(::NodeBuild);
using PackageConfigureFn = void(*)(::NodeConfigure);

struct PackageCandidate {
    /// Root directory of the package.
    std::filesystem::path path;
    PackageManifest manifest;
    LoadStatus status = LoadStatus::NonChecked;
    DynamicLibrary* library = nullptr;
    std::vector<std::string> providedAPIs;

    /// Resolved native library path (empty for data-only packages).
    std::filesystem::path libraryPath;
    PackageDiagnostic diagnostic;
    bool enabled = true;
    bool closeLibraryOnUnload = false;
    BlueprintId compositionBlueprint = InvalidBlueprintId;
    std::vector<BlueprintId> implementationBlueprints;
    /// Slots whose implementation belonged to this package and is retiring during unload.
    std::vector<NodeId> retiringSlots;
};

} // namespace Lattice
