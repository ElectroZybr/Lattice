#pragma once

#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/ExportTypes.hpp>
#include <Lattice/kernel/Package.hpp>
#include <Lattice/kernel/ServiceAPI.hpp>
#include <Lattice/kernel/Status.hpp>
#include <Lattice/kernel/Visibility.hpp>
#include <lattice-tools/Exception.hpp>
#include <lattice-tools/TypeName.hpp>

class NodeBuild;
class NodeConfigure;

namespace Lattice {

class NodeSystem;
struct Revision;
template <typename T> class ParamBuild;

namespace detail {
struct RuntimeAccess;
struct NodeRefInfo {
  void *ptr = nullptr;
  NodeId id = InvalidNodeId;
  uint64_t generation = 0;
};
struct ObservedObject {
  void *object = nullptr;
  NodeId node = InvalidNodeId;
};
LT_API NodeRefInfo referenceRaw(NodeSystem &runtime, NodeId id,
                                std::string_view typeKey);
LT_API void *resolveHandleRaw(NodeSystem &runtime, NodeId id,
                              uint64_t generation, const void *expected,
                              std::string_view typeKey);
LT_API void retainDependency(NodeSystem &runtime, NodeId consumer,
                             NodeId target);
LT_API bool recordingMutations(NodeSystem &runtime) noexcept;
LT_API bool nodeActive(NodeSystem &runtime, NodeId id,
                       uint64_t generation) noexcept;
LT_API void notifyDerived(NodeSystem &runtime, ExportId id);
LT_API void dropExport(NodeSystem &runtime, ExportId id);
} // namespace detail
namespace Meta {
struct Access;
}

template <typename T> struct Ref {
  T *ptr = nullptr;

  Ref() = default;
  Ref(T *object, NodeSystem *runtime = nullptr, NodeId node = InvalidNodeId,
      uint64_t generation = 0)
      : ptr(object), runtime_(runtime), node_(node), generation_(generation) {}

  NodeId id() const noexcept { return node_; }
  uint64_t generation() const noexcept { return generation_; }

  T *get() const noexcept { return ptr; }
  T *operator->() const noexcept { return ptr; }
  T &operator*() const noexcept { return *ptr; }

  bool exists() const noexcept { return ptr != nullptr; }
  explicit operator bool() const noexcept { return ptr != nullptr; }

private:
  friend struct detail::RuntimeAccess;
  friend struct Meta::Access;
  NodeSystem *runtime_ = nullptr;
  NodeId node_ = InvalidNodeId;
  uint64_t generation_ = 0;
};

// Build-only object capability. Runtime code receives ref(), never this
// builder.
template <class T> class ObjectBuild : public Ref<T> {
public:
  explicit ObjectBuild(Ref<T> ref) : Ref<T>(ref) {}
  ObjectBuild(const ObjectBuild &) = delete;
  ObjectBuild &operator=(const ObjectBuild &) = delete;
  ObjectBuild(ObjectBuild &&other) noexcept
      : Ref<T>(std::exchange(static_cast<Ref<T> &>(other), Ref<T>{})) {}
  ObjectBuild &operator=(ObjectBuild &&) = delete;

  Ref<T> ref() const;
  template <class Field, class Owner>
    requires(!std::is_function_v<Field>)
  ParamBuild<Field> param(std::string_view name, Field Owner::*member);
  /// Export a value that lives inside this object (nested field, container
  /// element).
  template <class Field>
  ParamBuild<Field> param(std::string_view name, Field &value);
  /// A field written through its own setter: a method or a callable (T&, const
  /// Field&) returning ParamResult — apply the value or refuse it. Rules, if
  /// any, run first.
  template <class Field, class Owner, class Setter>
    requires(!std::is_function_v<Field>)
  ParamBuild<Field> param(std::string_view name, Field Owner::*member,
                          Setter &&setter);
  /// A read-only derived param from a const getter method; locked by default.
  template <class Result, class Owner, bool Noexcept>
  ParamBuild<std::remove_cvref_t<Result>> param(std::string_view name,
                                                Result (Owner::*getter)()
                                                    const noexcept(Noexcept));
  /// A derived param from a getter method and a setter (T&, const Value&) ->
  /// ParamResult.
  template <class Result, class Owner, bool Noexcept, class Setter>
  ParamBuild<std::remove_cvref_t<Result>>
  param(std::string_view name,
        Result (Owner::*getter)() const noexcept(Noexcept), Setter &&setter);
  /// A derived param with getter, setter, and dynamic options provider.
  template <class Result, class Owner, bool Noexcept, class Setter,
            class Options>
  ParamBuild<std::remove_cvref_t<Result>>
  param(std::string_view name,
        Result (Owner::*getter)() const noexcept(Noexcept), Setter &&setter,
        Options &&options);
  /// A read-only derived param from a callable (const T&) -> ValueT; locked by
  /// default.
  template <class Getter>
    requires(!std::is_member_pointer_v<std::decay_t<Getter>> &&
             std::is_invocable_v<std::decay_t<Getter> &, const T &>)
  auto param(std::string_view name, Getter &&getter);
  /// A derived param from a callable getter and a setter.
  template <class Getter, class Setter>
    requires(!std::is_member_pointer_v<std::decay_t<Getter>> &&
             std::is_invocable_v<std::decay_t<Getter> &, const T &>)
  auto param(std::string_view name, Getter &&getter, Setter &&setter);
  /// A derived param from a callable getter, setter, and options provider.
  template <class Getter, class Setter, class Options>
    requires(!std::is_member_pointer_v<std::decay_t<Getter>> &&
             std::is_invocable_v<std::decay_t<Getter> &, const T &>)
  auto param(std::string_view name, Getter &&getter, Setter &&setter,
             Options &&options);
  /// Run this object's exports (params, actions, tables) on the thread of
  /// `queue`: `queue->call(work)` runs work there and returns when it is done;
  /// with `queue->post(work)` plain param writes are handed over without
  /// waiting. Declare it before the exports; the object then depends on the
  /// queue's node.
  template <class Queue> void executeOn(const Ref<Queue> &queue);
  // Methods may take ActionContext& as their first parameter. Every argument is
  // named.
  template <class Owner, class Result, class... Args>
  ExportId action(std::string_view name, Result (Owner::*member)(Args...),
                  ArgumentNames<detail::exportedArguments<Args...>> names = {});
  template <class Owner, class Result, class... Args>
  ExportId action(std::string_view name, Result (Owner::*member)(Args...) const,
                  ArgumentNames<detail::exportedArguments<Args...>> names = {});
  /// Action implemented in composition: callback(T&, [ActionContext&,]
  /// Args...).
  template <class... Args, class F>
    requires(!std::is_member_function_pointer_v<std::decay_t<F>>)
  ExportId action(std::string_view name, F &&callback,
                  ArgumentNames<sizeof...(Args)> names = {});
  template <class Owner, class Result, class... Args>
  ExportId
  globalAction(std::string_view name, Result (Owner::*member)(Args...),
               ArgumentNames<detail::exportedArguments<Args...>> names = {});
  template <class Owner, class Result, class... Args>
  ExportId
  globalAction(std::string_view name, Result (Owner::*member)(Args...) const,
               ArgumentNames<detail::exportedArguments<Args...>> names = {});
  template <class F> void onRetire(F &&callback);
  /// Called on the host at each maintain(), only while this object is active.
  template <class F> void onMaintain(F &&callback);
  template <class F> void readyToDestroy(F &&callback);
  /// Run this object as the branch service: run(T&[, idle]) until stop(T&).
  template <class Run, class Stop>
  void service(Run run, Stop stop,
               ::ServiceLaunch launch = ::ServiceLaunch::Worker);
  /// The node shows `status`, which the object owns (a member): tools read it
  /// without the owner's queue. A service shows its own unless the object
  /// declares one.
  void status(const Status &status);
};

// Optional arguments are snapshots of existing objects.
template <typename T> struct OptionalRef : Ref<T> {
  using Ref<T>::Ref;
};

/**
 * Selects an implementation, unlike Focus which selects an existing instance.
 *
 * The choices are the implementations of T that packages declare
 * (Implementation). A new slot is empty; one implementation fills it on first
 * need (ref(), the end of the composition, maintain), several wait for select()
 * or its choice param (config, CLI). select() returns false while the old
 * implementation retires; maintain() finishes it.
 */
class LT_API SlotBase {
  friend struct detail::RuntimeAccess;
  friend struct Meta::Access;

protected:
  NodeSystem *runtime_ = nullptr;
  NodeId id_ = InvalidNodeId;
  uint64_t generation_ = 0;

  void *getRaw(std::string_view typeKey) const;
  detail::NodeRefInfo refRaw(std::string_view typeKey) const;

public:
  SlotBase() = default;
  SlotBase(NodeSystem &runtime, NodeId id);
  bool valid() const noexcept;
  NodeId id() const noexcept { return id_; }
  bool select(std::string_view name);
};

template <typename T> class Slot : public SlotBase {
public:
  using SlotBase::SlotBase;
  T *get() const { return static_cast<T *>(getRaw(typeKey<T>())); }
  T *operator->() const { return get(); }
  T &operator*() const { return *get(); }
  bool exists() const { return get() != nullptr; }
  explicit operator bool() const { return exists(); }
  /// Snapshot of the selected object, suitable for constructor injection. An
  /// empty slot with a single implementation fills itself first.
  Ref<T> ref() const {
    const auto info = refRaw(typeKey<T>());
    return Ref<T>{static_cast<T *>(info.ptr), runtime_, info.id,
                  info.generation};
  }

  /// Composition of an Implementation: builds it on the slot and checks its
  /// API.
  template <auto Compose> static uint32_t compose(::NodeBuild &branch);
};

namespace detail {
struct RuntimeAccess {
  template <class T> static NodeSystem *of(const Ref<T> &ref) noexcept {
    return ref.runtime_;
  }
  static NodeSystem *of(const SlotBase &slot) noexcept { return slot.runtime_; }
};
} // namespace detail

/**
 * Dynamic 0..N children of one API owned by a single branch.
 *
 * Unlike Builder, Collection operates strictly within its own parent branch and
 * resolves implementations from the registered catalog of T (or T itself when
 * composable without separate implementations).
 */
class LT_API CollectionBase {
protected:
  NodeSystem *runtime_ = nullptr;
  NodeId owner_ = InvalidNodeId;
  uint64_t ownerGeneration_ = 0;
  BlueprintId api_ = InvalidBlueprintId;

  detail::NodeRefInfo findRaw(std::string_view name) const;

public:
  CollectionBase() = default;
  CollectionBase(NodeSystem &runtime, NodeId owner, BlueprintId api);

  bool valid() const noexcept;
  explicit operator bool() const noexcept { return valid(); }
  NodeId owner() const noexcept { return owner_; }

  std::vector<std::string> implementations() const;
  NodeId add(std::string_view name, std::string_view implementation = {}) const;
  bool remove(std::string_view name) const;
  bool remove(NodeId child) const;
  bool contains(std::string_view name) const;
  std::vector<std::string> names() const;
};

template <typename T> class Collection : public CollectionBase {
public:
  using CollectionBase::CollectionBase;
  Ref<T> find(std::string_view name) const {
    const auto info = findRaw(name);
    return Ref<T>{static_cast<T *>(info.ptr), runtime_, info.id,
                  info.generation};
  }
};

/// An Implementation of API built by `Compose(NodeBuild&)`, which returns the
/// object it constructs on the slot (`slot.construct<Impl, API>(...)`).
template <class API, auto Compose>
constexpr Implementation
implementation(std::string_view name,
               void (*configure)(::NodeConfigure) = nullptr) {
  return {.api = typeKey<API>(),
          .name = name,
          .compose = &Slot<API>::template compose<Compose>,
          .configure = configure};
}

/**
 * @brief Runtime handle to a contextual choice in one branch scope.
 *
 * Copies observe later branch focus/reset operations. ref() takes a snapshot
 * for constructor injection; changing focus never rebinds an existing C++
 * reference. The handle neither owns the target nor registers a dependency by
 * itself.
 */
class LT_API FocusBase {
protected:
  NodeSystem *runtime_ = nullptr;
  ContextScopeId scope_ = InvalidContextScopeId;
  RoleId role_ = InvalidRoleId;
  NodeId owner_ = InvalidNodeId;
  uint64_t ownerGeneration_ = 0;

  void *getRaw(std::string_view typeKey) const;
  detail::NodeRefInfo refRaw(std::string_view typeKey) const;
  void setNode(NodeId targetId, std::string_view typeKey);
  void setObject(const void *object, std::string_view typeKey);
  void observeRaw(NodeId targetOwner, uint64_t targetGeneration,
                  std::function<void()> callback) const;

public:
  FocusBase() = default;
  FocusBase(NodeSystem &runtime, ContextScopeId scope, RoleId role);

  bool valid() const noexcept;
  NodeId id() const;

  /// Remove this scope's explicit target and restore normal inherited
  /// resolution.
  void reset();
};

template <typename T> class Focus : public FocusBase {
public:
  using FocusBase::FocusBase;
  T *get() const { return static_cast<T *>(getRaw(typeKey<T>())); }
  T *operator->() const { return get(); }
  T &operator*() const { return *get(); }
  explicit operator bool() const { return get() != nullptr; }

  /// Resolve the current selection into a non-owning, generation-checked
  /// snapshot. Throws for a missing/ambiguous role or an expired scope.
  Ref<T> ref() const {
    const auto info = refRaw(typeKey<T>());
    return Ref<T>{static_cast<T *>(info.ptr), runtime_, info.id,
                  info.generation};
  }

  /// Select a live compatible object as this scope's explicit target (runtime
  /// switch, e.g. the active controller under the cursor). Existing references
  /// are not rebound.
  template <class U> void set(const Ref<U> &target);
  /// Select by object: the node of `object` among the objects this scope may
  /// focus (its own subtree and visible candidates). Error when it is none of
  /// them.
  void set(T *object) { setObject(object, typeKey<T>()); }

  /// Lazily (in maintain) call callback(owner&, focus) after this role changes,
  /// while `owner` is alive. The way to react to a Context change without
  /// polling.
  template <class U, class F>
  void onChange(const Ref<U> &owner, F callback) const;
};

} // namespace Lattice

/// ссылка на объект дерева
using Lattice::Ref;

/// ссылка на слот апи в котором может находится его реализация
using Lattice::Slot;

/// контекстный выбор существующего объекта в scope ветки
using Lattice::Focus;

/// динамическая коллекция дочерних узлов одного API в пределах ветки
using Lattice::Collection;
