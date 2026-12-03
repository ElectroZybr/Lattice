#include <Lattice/Composition.hpp>
#include "SlotAPI.hpp"

namespace {

struct SlotImplObject : LatticeTest::TestSlotAPI {
    int value() const override { return 42; }
};

auto composeSlotImpl(NodeBuild& node) {
    return node.construct<SlotImplObject, LatticeTest::TestSlotAPI>();
}

constinit const Lattice::Implementation implementations[] = {
    Lattice::implementation<LatticeTest::TestSlotAPI, composeSlotImpl>("Answer"),
};

} // namespace

extern "C" constinit const Lattice::Package lattice_package{
    .id = "SlotImpl",
    .name = "Slot Implementation",
    .description = "Provides the test Answer slot implementation",
    .author = "Lattice Team",
    .license = "GPL-3.0-only",
    .homepage = "https://latticelab.dev",
    .version = {1, 0, 0},
    .implementations = implementations,
};
