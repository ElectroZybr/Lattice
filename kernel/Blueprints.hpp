#pragma once

#include <initializer_list>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/Package.hpp>
#include <Lattice/kernel/Visibility.hpp>
#include <lattice-tools/TypeName.hpp>
#include <lattice-tools/ObjectRegistry.hpp>

class NodeBuild;
class NodeConfigure;

namespace Lattice {

struct BlueprintOps {
    void (*destroy)(void*) = nullptr;
    void (*deallocate)(void*) = nullptr;
};

struct BlueprintMeta {
    void (*compose)(::NodeBuild) = nullptr;
    /// Repeatable wiring of the composed branch with the current tree (optional).
    void (*configure)(::NodeConfigure) = nullptr;
    // Slot composition owns a subtree and returns the node exposing its API.
    std::function<NodeId(::NodeBuild&)> composeSlot;
    void* (*allocate)() = nullptr;
    const BlueprintOps* ops = nullptr;
};

struct LT_API Blueprint {
    std::string name;
    std::vector<BlueprintId> bases;
    BlueprintMeta meta;
    std::vector<void* (*)(void*)> upcasts;

    /// The name without qualifiers, in template arguments too: `CallStage<Verlet>`.
    std::string shortName() const;
    std::string_view namespaceName() const noexcept;
};

class LT_API Blueprints : public ObjectRegistry<Blueprint, BlueprintId, std::string> {
    using Base = ObjectRegistry<Blueprint, BlueprintId, std::string>;

public:
    BlueprintId create(Blueprint blueprint) {
        ++revision_;
        return Base::create(std::move(blueprint));
    }

    BlueprintId create(Blueprint blueprint, std::optional<std::string> key, bool overwrite = false) {
        ++revision_;
        return Base::create(std::move(blueprint), std::move(key), overwrite);
    }

    /// Monotonically increases on blueprint creation, removal, or storage reset.
    uint64_t revision() const noexcept { return revision_; }

    /// Remove a blueprint from the registry and strip references to it from bases.
    bool remove(BlueprintId id);

    /// Drop object allocation/destruction hooks pointing into a soon-unloaded library.
    void clearStorage(BlueprintId id);

    BlueprintId addComposition(std::string_view name, void (*compose)(::NodeBuild),
        void (*configure)(::NodeConfigure) = nullptr);

    /// A slot implementation, named `<package>::<name>` (just `<name>` without a package).
    /// The same name again is the same implementation; another function under it is an error.
    BlueprintId addImplementation(const Implementation& implementation, std::string_view package = {});

    /// Slot implementations of `api`, in registration order.
    std::vector<BlueprintId> implementations(BlueprintId api) const;

    BlueprintId add(
        std::string_view name,
        std::initializer_list<BlueprintId> bases = {}
    );

    BlueprintId resolveImplementation(
        BlueprintId api,
        std::string_view nameSpace = {}
    ) const;

    BlueprintId find(
        std::string_view name,
        std::string_view nameSpace = {}
    ) const;

    void* cast(BlueprintId from, BlueprintId to, void* object) const;

    BlueprintId resolve(std::string_view name) const;

    void addBase(BlueprintId derived, BlueprintId base);

    bool isA(BlueprintId derived, BlueprintId base) const;

    void dumpTree() const;

    template<typename T>
    BlueprintId find() const {
        return find(typeKey<T>());
    }

    template<typename T>
    BlueprintId id() const {
        const BlueprintId result = find<T>();
        if (result == InvalidId)
            throw Exception<Blueprints>("Blueprint '{}' not found", typeKey<T>());
        return result;
    }

private:
    static void validateName(std::string_view name);
    uint64_t revision_ = 0;
};

}
