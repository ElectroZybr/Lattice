#pragma once

#include <Lattice/kernel/Builder.hpp>
#include <Lattice/kernel/Choices.hpp>
#include <Lattice/kernel/DependencyGraph.hpp>
#include <Lattice/kernel/Exports.hpp>
#include <Lattice/kernel/Mutations.hpp>
#include <Lattice/kernel/NodeContext.hpp>
#include <Lattice/kernel/NodeFactory.hpp>
#include <Lattice/kernel/NodeOps.hpp>
#include <Lattice/kernel/NodeQuery.hpp>
#include <Lattice/kernel/NodeRegistry.hpp>
#include <Lattice/kernel/Visibility.hpp>

namespace Lattice {

class PackageManager;

class LT_API NodeSystem {
public:
  Blueprints &blueprints;
  Mutations mutations;
  NodeRegistry registry;
  DependencyGraph dependencies;
  NodeFactory factory;
  NodeContext context;
  NodeQuery query;
  Exports exports;
  Choices choices;
  NodeOps ops;
  Builder builder;
  PackageManager *packages = nullptr;

  NodeSystem(Blueprints &blueprints)
      : blueprints(blueprints), factory(*this), context(registry),
        query(registry, blueprints, context), choices(*this), ops(*this),
        builder(*this) {
    exports.bindMutations(
        &mutations, &registry, [](const void *reg, NodeId id) -> uint64_t {
          const auto *nodes = static_cast<const NodeRegistry *>(reg);
          return nodes->get(id) ? nodes->generation(id) : 0;
        });
  }

  NodeSystem(const NodeSystem &) = delete;
  NodeSystem &operator=(const NodeSystem &) = delete;
};

} // namespace Lattice
