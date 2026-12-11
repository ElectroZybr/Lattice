#pragma once

#include "Lattice/kernel/BasicTable.hpp"
#include "Lattice/kernel/Context.hpp"
#include "Lattice/kernel/DLLoader.hpp"
#include "Lattice/kernel/MetaAccess.hpp"
#include "Lattice/kernel/NodeViews.hpp"
#include "Lattice/kernel/PackageManager.hpp"
#include "lattice-tools/Fixture.hpp"

namespace Lattice {

/// Register `Compose` as the implementation `name` of the slot's API and select
/// it.
template <auto Compose, class API>
bool choose(Slot<API> &slot, std::string_view name) {
  Lattice::Meta::system(slot)->blueprints.addImplementation(
      implementation<API, Compose>(name));
  return slot.select(name);
}

struct RuntimeFixture : public Fixture {
  Context run_ctx;
  NodeId root = InvalidNodeId;
  DLLoader dlLoader;
  PackageManager packageManager;

  ~RuntimeFixture() override { run_ctx.nodes.ops.destroyBranch(root); }

  RuntimeFixture() : packageManager(run_ctx.nodes, dlLoader) {
    run_ctx.nodes.packages = &packageManager;
    root = run_ctx.nodes.factory.folder(InvalidNodeId, "Root");
  }

  ::NodeBuild build(NodeId id) {
    run_ctx.nodes.registry.require(id);
    return ::NodeBuild{id, run_ctx.nodes};
  }
};

} // namespace Lattice
