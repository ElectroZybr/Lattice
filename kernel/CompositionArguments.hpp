#pragma once

#include <Lattice/kernel/NodeHandlers.hpp>
#include <type_traits>
#include <utility>

namespace Lattice::detail {

// Normalize aliases before taking a snapshot so slot replacement/id reuse
// expires old refs.
template <class T> Ref<T> reference(NodeSystem &runtime, NodeId id) {
  const auto info = referenceRaw(runtime, id, typeKey<T>());
  return Ref<T>{static_cast<T *>(info.ptr), &runtime, info.id, info.generation};
}

template <class T> T &resolveHandle(Ref<T> ref, NodeSystem &runtime) {
  if (!ref || detail::RuntimeAccess::of(ref) != &runtime ||
      ref.id() == InvalidNodeId)
    throw Exception<NodeSystem>(
        "Composition argument requires a live handle from this runtime");
  return *static_cast<T *>(resolveHandleRaw(runtime, ref.id(), ref.generation(),
                                            ref.get(), typeKey<T>()));
}

template <class T> T &attach(Ref<T> ref, NodeSystem &runtime, NodeId consumer) {
  auto &object = resolveHandle(ref, runtime);
  retainDependency(runtime, consumer, ref.id());
  return object;
}

template <class T> struct CompositionArgument {
  template <class U>
  static decltype(auto) resolve(U &&value, NodeSystem &, NodeId) {
    return std::forward<U>(value);
  }
};

template <class T> struct CompositionArgument<Ref<T>> {
  static T &resolve(Ref<T> value, NodeSystem &runtime, NodeId consumer) {
    return attach(value, runtime, consumer);
  }
};

template <class T> struct CompositionArgument<ObjectBuild<T>> {
  static T &resolve(const ObjectBuild<T> &value, NodeSystem &runtime,
                    NodeId consumer) {
    return attach(value.ref(), runtime, consumer);
  }
};

template <class T> struct CompositionArgument<OptionalRef<T>> {
  static T *resolve(OptionalRef<T> value, NodeSystem &runtime,
                    NodeId consumer) {
    if (detail::RuntimeAccess::of(value) &&
        detail::RuntimeAccess::of(value) != &runtime)
      throw Exception<NodeSystem>(
          "Optional dependency belongs to another runtime");
    return value ? &attach<T>(value, runtime, consumer) : nullptr;
  }
};

template <class T>
decltype(auto) compositionArgument(T &&value, NodeSystem &runtime,
                                   NodeId consumer) {
  return CompositionArgument<std::remove_cvref_t<T>>::resolve(
      std::forward<T>(value), runtime, consumer);
}

} // namespace Lattice::detail
