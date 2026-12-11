#pragma once

#include <Lattice/kernel/NodeHandlers.hpp>
#include <Lattice/kernel/NodeSystem.hpp>
#include <Lattice/kernel/NodeViews.hpp>

namespace Lattice::Meta {

struct Access {
  static NodeSystem &system(const ::NodeBuild &node) noexcept {
    return node.nodeSystem_;
  }
  template <class T> static NodeSystem *system(const Ref<T> &ref) noexcept {
    return ref.runtime_;
  }
  template <class T> static NodeSystem *system(const Slot<T> &slot) noexcept {
    return slot.runtime_;
  }
};

/// Explicit kernel boundary crossing for meta-infrastructure packages
/// (serializers, layout bridges, undo replay, cross-branch tools) and tests.
/// Ordinary packages must only include <Lattice/Composition.hpp>.
inline NodeSystem &system(const ::NodeBuild &node) noexcept {
  return Access::system(node);
}

template <class T> inline NodeSystem *system(const Ref<T> &ref) noexcept {
  return Access::system(ref);
}

template <class T> inline NodeSystem *system(const Slot<T> &slot) noexcept {
  return Access::system(slot);
}

} // namespace Lattice::Meta
