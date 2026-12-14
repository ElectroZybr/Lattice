#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <Lattice/kernel/CompositionArguments.hpp>
#include <Lattice/kernel/Exports.hpp>
#include <Lattice/kernel/ExportsView.hpp>
#include <Lattice/kernel/Mutations.hpp>
#include <Lattice/kernel/NodeHandlers.hpp>
#include <Lattice/kernel/PackagesView.hpp>
#include <Lattice/kernel/ServiceAPI.hpp>
#include <Lattice/kernel/StatusView.hpp>
#include <Lattice/kernel/TreeView.hpp>
#include <Lattice/kernel/Visibility.hpp>
#include <lattice-tools/Exception.hpp>
#include <lattice-tools/TypeName.hpp>

class LT_API NodeBuild {
  template <class> friend class Lattice::Slot;
  template <class> friend class Lattice::ObjectBuild;
  friend struct Lattice::Meta::Access;
  Lattice::NodeId id_;
  Lattice::NodeSystem &nodeSystem_;
  uint64_t generation_;

public:
  NodeBuild(Lattice::NodeId id, Lattice::NodeSystem &nodeSystem);

  NodeBuild(const NodeBuild &) = delete;
  NodeBuild &operator=(const NodeBuild &) = delete;
  NodeBuild(NodeBuild &&other) noexcept
      : id_(std::exchange(other.id_, Lattice::InvalidNodeId)),
        nodeSystem_(other.nodeSystem_),
        generation_(std::exchange(other.generation_, 0)) {}
  NodeBuild &operator=(NodeBuild &&) = delete;

  /// Construct the composition's own object, retaining its package identity and
  /// children.
  template <class T, class... APIs, class... Args>
  Lattice::ObjectBuild<T> construct(Args &&...args) {
    check();
    const auto type = ensureObject<T, APIs...>();
    constructWith<T>(
        [&](ConstructFn fn, void *opaque) {
          constructRaw(type, fn, opaque, objectOps<T>());
        },
        std::forward<Args>(args)...);
    return Lattice::ObjectBuild<T>{
        Lattice::detail::reference<T>(nodeSystem_, id_)};
  }

  /// construct() and publish the branch's object as a Context candidate, like
  /// emplaceShared.
  template <class T, class... APIs, class... Args>
  Lattice::ObjectBuild<T> constructShared(Args &&...args) {
    auto object = construct<T, APIs...>(std::forward<Args>(args)...);
    shareApis<T, APIs...>(id_);
    return object;
  }

  template <class T, class... APIs, class... Args>
  Lattice::ObjectBuild<T> emplace(std::string_view instance, Args &&...args) {
    check();
    const auto type = ensureObject<T, APIs...>();
    const auto info = constructWith<T>(
        [&](ConstructFn fn, void *opaque) {
          return emplaceRaw(type, instance, fn, opaque, objectOps<T>());
        },
        std::forward<Args>(args)...);
    return Lattice::ObjectBuild<T>{Ref<T>{
        static_cast<T *>(info.ptr), &nodeSystem_, info.id, info.generation}};
  }

  template <class T>
  Lattice::OptionalRef<T>
  find(std::string_view instance = Lattice::DefaultInstanceName) const {
    check();
    const auto info = findChildRaw(Lattice::typeKey<T>(), instance);
    return {static_cast<T *>(info.ptr), &nodeSystem_, info.id, info.generation};
  }

  template <class T>
  Ref<T>
  require(std::string_view instance = Lattice::DefaultInstanceName) const {
    check();
    const auto info = requireChildRaw(Lattice::typeKey<T>(), instance);
    return Ref<T>{static_cast<T *>(info.ptr), &nodeSystem_, info.id,
                  info.generation};
  }

  /// Snapshot of the nearest ancestor whose own object provides T: the object a
  /// nested composition (a slot implementation, a viewport's controller)
  /// belongs to.
  template <class T> Ref<T> owner() const {
    check();
    const auto info = ownerProvidingRaw(Lattice::typeKey<T>());
    return Ref<T>{static_cast<T *>(info.ptr), &nodeSystem_, info.id,
                  info.generation};
  }

  /// Every child of this branch providing T — built here, by the configuration
  /// or later — is a candidate of role T in this branch's scope: focus points
  /// below choose among them, other branches do not see them.
  template <class T> void candidates() {
    check();
    collectCandidatesRaw(Lattice::typeKey<T>(), ensureObject<T>());
  }

  /// Borrow Context candidates (and fallback target) for role T from another
  /// branch's node `source`, so focus points in this branch can select among
  /// `source`'s candidates without moving into its subtree.
  template <class T, class U>
  void candidatesFrom(const Ref<U> &source,
                      std::string_view role = Lattice::typeKey<T>()) {
    check();
    Lattice::detail::resolveHandle(source, nodeSystem_);
    borrowCandidatesRaw(source.id(), role);
  }

  template <class T, class... APIs, class... Args>
  Lattice::ObjectBuild<T> emplaceShared(std::string_view instance,
                                        Args &&...args) {
    check();
    auto object = emplace<T, APIs...>(instance, std::forward<Args>(args)...);
    shareApis<T, APIs...>(object.id());
    return object;
  }

  /// Nest another package's composition (registered by its id) or an
  /// implementation from the catalog (`Package::Name`) as a child branch: the
  /// same node `Builder::add` builds later. A failure rolls back together with
  /// the enclosing composition.
  Lattice::NodeId
  compose(std::string_view composition,
          std::string_view instance = Lattice::DefaultInstanceName);

  // Return a temporary build capability for a structural subbranch.
  NodeBuild branch(std::string_view name);

  template <typename API>
  Slot<API> addSlot(std::string_view instance = Lattice::DefaultInstanceName) {
    check();
    return Slot<API>{nodeSystem_, addSlotRaw(ensureObject<API>(), instance)};
  }

  /// Manage 0..N dynamic children providing API within this branch.
  template <typename API> Collection<API> collection() {
    check();
    return Collection<API>{nodeSystem_, id_, ensureObject<API>()};
  }

  /// Create a child folder `name` and return a Collection<API> over it.
  template <typename API> Collection<API> addCollection(std::string_view name) {
    return branch(name).template collection<API>();
  }

  /**
   * @brief Obtain the contextual role owned by this branch.
   * @param role Defaults to the registered API type key.
   *
   * An empty local scope inherits parent candidates/choices. Creating a Focus
   * does not resolve a target, acquire ownership, or create dependency edges.
   */
  template <class T>
  Focus<T> focus(std::string_view role = Lattice::typeKey<T>()) {
    check();
    Lattice::RoleId roleId = Lattice::InvalidRoleId;
    const auto scope = declareFocusRaw(role, roleId);
    return Focus<T>{nodeSystem_, scope, roleId};
  }

  /// Focus this branch on a live, compatible Context candidate. No ownership
  /// change.
  template <class T, class U> void focus(Ref<U> target) {
    check();
    Lattice::detail::resolveHandle(target, nodeSystem_);
    setBranchFocusRaw(Lattice::typeKey<T>(), target.id(),
                      Lattice::typeKey<T>());
  }

  template <class T> Ref<T> mount() {
    check();
    const auto info = mountSharedRaw(Lattice::typeKey<T>());
    return Ref<T>{static_cast<T *>(info.ptr), &nodeSystem_, info.id,
                  info.generation};
  }

  template <typename T>
  Lattice::ParamBuild<T> param(std::string_view name, T &value) {
    check();
    auto &exports = exportsRef();
    const auto id = exports.param(id_, name, value);
    registerLocalExport(name);
    return {exports, id};
  }

  /// A read-only derived param on this node from a callable `() -> ValueT`;
  /// locked by default.
  template <class Getter>
    requires(std::is_invocable_v<std::decay_t<Getter> &>)
  auto param(std::string_view name, Getter &&getter) {
    using Get = std::decay_t<Getter>;
    using ValueT = std::remove_cvref_t<std::invoke_result_t<Get &>>;
    check();
    auto &exports = exportsRef();
    const auto id = exports.accessor<ValueT>(
        id_, name,
        [get = Get(std::forward<Getter>(getter))]() mutable -> ValueT {
          return std::invoke(get);
        },
        [paramName =
             std::string(name)](const ValueT &) -> Lattice::ParamResult {
          return Lattice::reject(Lattice::ParamError::Invalid,
                                 std::format("'{}' is read-only", paramName));
        },
        {}, true);
    exports.lock(id, true);
    registerLocalExport(name);
    return Lattice::ParamBuild<ValueT>{exports, id};
  }

  /// A derived param on this node with getter and setter `(const ValueT&) ->
  /// ParamResult`.
  template <class Getter, class Setter>
    requires(std::is_invocable_v<std::decay_t<Getter> &>)
  auto param(std::string_view name, Getter &&getter, Setter &&setter) {
    using Get = std::decay_t<Getter>;
    using Set = std::decay_t<Setter>;
    using ValueT = std::remove_cvref_t<std::invoke_result_t<Get &>>;
    static_assert(
        std::is_invocable_r_v<Lattice::ParamResult, Set &, const ValueT &>,
        "A node param setter must accept (const ValueT&) and return "
        "ParamResult");
    check();
    auto &exports = exportsRef();
    const auto id = exports.accessor<ValueT>(
        id_, name,
        [get = Get(std::forward<Getter>(getter))]() mutable -> ValueT {
          return std::invoke(get);
        },
        [set = Set(std::forward<Setter>(setter))](const ValueT &value) mutable
            -> Lattice::ParamResult { return std::invoke(set, value); },
        {}, true);
    registerLocalExport(name);
    return Lattice::ParamBuild<ValueT>{exports, id};
  }

  /// A derived param on this node with getter, setter, and options `() ->
  /// std::vector<ValueT>`.
  template <class Getter, class Setter, class Options>
    requires(std::is_invocable_v<std::decay_t<Getter> &>)
  auto param(std::string_view name, Getter &&getter, Setter &&setter,
             Options &&options) {
    using Get = std::decay_t<Getter>;
    using Set = std::decay_t<Setter>;
    using Opt = std::decay_t<Options>;
    using ValueT = std::remove_cvref_t<std::invoke_result_t<Get &>>;
    static_assert(
        std::is_invocable_r_v<Lattice::ParamResult, Set &, const ValueT &>,
        "A node param setter must accept (const ValueT&) and return "
        "ParamResult");
    static_assert(
        std::is_invocable_r_v<std::vector<ValueT>, Opt &>,
        "A node param options callback must return std::vector<ValueT>");
    check();
    auto &exports = exportsRef();
    const auto id = exports.accessor<ValueT>(
        id_, name,
        [get = Get(std::forward<Getter>(getter))]() mutable -> ValueT {
          return std::invoke(get);
        },
        [set = Set(std::forward<Setter>(setter))](const ValueT &value) mutable
            -> Lattice::ParamResult { return std::invoke(set, value); },
        [opt = Opt(std::forward<Options>(options))]() mutable {
          return std::invoke(opt);
        },
        true);
    registerLocalExport(name);
    return Lattice::ParamBuild<ValueT>{exports, id};
  }

  template <typename T>
  Lattice::ParamBuild<T> globalParam(std::string_view name, T &value) {
    check();
    auto &exports = exportsRef();
    const auto id = exports.param(id_, name, value);
    registerGlobalExport(name);
    return {exports, id};
  }

  template <typename... Args, typename F>
  Lattice::ExportId action(std::string_view name, F &&callback,
                           Lattice::ArgumentNames<sizeof...(Args)> names = {}) {
    check();
    auto &exports = exportsRef();
    const auto id =
        exports.action<Args...>(id_, name, std::forward<F>(callback), names);
    registerLocalExport(name);
    return id;
  }

  template <typename... Args, typename F>
  Lattice::ExportId
  globalAction(std::string_view name, F &&callback,
               Lattice::ArgumentNames<sizeof...(Args)> names = {}) {
    check();
    auto &exports = exportsRef();
    const auto id =
        exports.action<Args...>(id_, name, std::forward<F>(callback), names);
    registerGlobalExport(name);
    return id;
  }

  void alias(std::string_view name, Lattice::ExportId target);
  void globalAlias(std::string_view name, Lattice::ExportId target);
  void allowAliases();
  Lattice::ParamResult addAlias(std::string_view name,
                                std::string_view targetPath,
                                std::span<const Lattice::Value> boundArgs = {});

  Lattice::TreeView tree() const;
  Lattice::StatusView statuses() const;
  Lattice::MutationsView mutations() const;
  Lattice::PackagesView packages() const;
  // Runtime views for infrastructure objects (routers, shells); pass to
  // constructors.
  ExportsView exports() const;

  // helpers
  Lattice::NodeId id() const noexcept { return id_; }
  std::string_view name() const;
  Lattice::NodeId parent() const;
  Lattice::NodeKind kind() const;
  Lattice::BlueprintId blueprint() const;
  Lattice::BlueprintId implementation() const;

private:
  struct BaseSpec {
    std::string_view name;
    void *(*upcast)(void *) = nullptr;
  };
  using ConstructFn = void (*)(void *storage, Lattice::NodeId consumer,
                               void *opaque);

  template <class T> static const Lattice::BlueprintOps *objectOps() noexcept {
    static const Lattice::BlueprintOps ops{
        .destroy =
            [](void *ptr) {
              auto *object = static_cast<T *>(ptr);
              std::destroy_at(object);
              std::allocator<T>{}.deallocate(object, 1);
            },
        .deallocate =
            [](void *ptr) {
              std::allocator<T>{}.deallocate(static_cast<T *>(ptr), 1);
            },
    };
    return &ops;
  }

  template <class T, class... Bases>
  Lattice::BlueprintId
  ensureObject(std::string_view name = Lattice::typeKey<T>()) {
    static_assert((std::is_convertible_v<T *, Bases *> && ...),
                  "Provided APIs must be public unambiguous C++ bases");
    (ensureObject<Bases>(), ...);
    std::array<BaseSpec, sizeof...(Bases)> bases{{
        BaseSpec{Lattice::typeKey<Bases>(),
                 +[](void *ptr) -> void * {
                   return static_cast<Bases *>(static_cast<T *>(ptr));
                 }}...,
    }};
    return ensureObjectRaw(
        name, +[]() -> void * { return std::allocator<T>{}.allocate(1); },
        objectOps<T>(), bases);
  }

  template <class T, class Invoke, class... Args>
  decltype(auto) constructWith(Invoke &&invoke, Args &&...args) {
    auto arguments = std::forward_as_tuple(std::forward<Args>(args)...);
    struct Arguments {
      Lattice::NodeSystem &runtime;
      decltype(arguments) &values;
    } context{nodeSystem_, arguments};
    return invoke(
        [](void *storage, Lattice::NodeId consumer, void *opaque) {
          auto &ctx = *static_cast<Arguments *>(opaque);
          std::apply(
              [&](auto &&...values) {
                std::construct_at(static_cast<T *>(storage),
                                  Lattice::detail::compositionArgument(
                                      std::forward<decltype(values)>(values),
                                      ctx.runtime, consumer)...);
              },
              std::move(ctx.values));
        },
        &context);
  }

  template <class T, class... APIs> void shareApis(Lattice::NodeId target) {
    shareApi(target, ensureObject<T>());
    (shareApi(target, ensureObject<APIs>()), ...);
  }

  void check() const;
  Lattice::Exports &exportsRef() const noexcept;
  void registerLocalExport(std::string_view name);
  void registerGlobalExport(std::string_view name);
  Lattice::BlueprintId ensureObjectRaw(std::string_view name,
                                       void *(*allocate)(),
                                       const Lattice::BlueprintOps *ops,
                                       std::span<const BaseSpec> bases);
  void constructRaw(Lattice::BlueprintId type, ConstructFn fn, void *opaque,
                    const Lattice::BlueprintOps *ops);
  Lattice::detail::NodeRefInfo emplaceRaw(Lattice::BlueprintId type,
                                          std::string_view instance,
                                          ConstructFn fn, void *opaque,
                                          const Lattice::BlueprintOps *ops);
  void shareApi(Lattice::NodeId id, Lattice::BlueprintId api);
  Lattice::detail::NodeRefInfo findChildRaw(std::string_view typeKey,
                                            std::string_view instance) const;
  Lattice::detail::NodeRefInfo requireChildRaw(std::string_view typeKey,
                                               std::string_view instance) const;
  Lattice::detail::NodeRefInfo
  ownerProvidingRaw(std::string_view typeKey) const;
  void collectCandidatesRaw(std::string_view role, Lattice::BlueprintId api);
  void borrowCandidatesRaw(Lattice::NodeId sourceOwner, std::string_view role);
  Lattice::NodeId addSlotRaw(Lattice::BlueprintId api,
                             std::string_view instance);
  Lattice::ContextScopeId declareFocusRaw(std::string_view role,
                                          Lattice::RoleId &outRole);
  void setBranchFocusRaw(std::string_view role, Lattice::NodeId targetId,
                         std::string_view targetTypeKey);
  Lattice::detail::NodeRefInfo mountSharedRaw(std::string_view typeKey);

  static void
  executeOnRaw(Lattice::NodeSystem &runtime, Lattice::NodeId objectId,
               std::function<void(const std::function<void()> &)> call,
               std::function<void(std::function<void()>)> post);
  static void onMaintainRaw(Lattice::NodeSystem &runtime, Lattice::NodeId id,
                            std::function<void(void *)> callback);
  static void onRetireRaw(Lattice::NodeSystem &runtime, Lattice::NodeId id,
                          std::function<void(void *)> callback);
  static void readyToDestroyRaw(Lattice::NodeSystem &runtime,
                                Lattice::NodeId id,
                                std::function<bool(const void *)> callback);
  static void bindStatusRaw(Lattice::NodeSystem &runtime, Lattice::NodeId id,
                            const Lattice::Status &status);
  static void
  bindServiceRaw(Lattice::NodeSystem &runtime, Lattice::NodeId id,
                 std::function<void(const std::function<void()> &)> run,
                 std::function<void()> stop, ::ServiceLaunch launch);
};

/**
 * @brief Wiring of a composed branch with the current tree.
 *
 * A package may export `extern "C" void configure(NodeConfigure root)` next to
 * compose (a slot variant passes it to choice). The runtime calls it after
 * compose and again in maintain when the branch subtree changes, a node it
 * looked up retires, or a Context role it read (focus/focusId) changes. It only
 * queries and assigns plain values to objects: it never creates nodes. Results
 * are not dependencies: a retiring child is dropped by the next configure
 * (before it is destroyed) instead of retiring its consumer.
 */
template <class T> struct ConfiguredNode;

class LT_API NodeConfigure {
  Lattice::NodeId id_ = Lattice::InvalidNodeId;
  Lattice::NodeSystem *nodeSystem_ = nullptr;
  Lattice::NodeId observer_ = Lattice::InvalidNodeId;

public:
  NodeConfigure(Lattice::NodeId id, Lattice::NodeSystem &nodeSystem,
                Lattice::NodeId observer)
      : id_(id), nodeSystem_(&nodeSystem), observer_(observer) {}

  Lattice::NodeId id() const noexcept { return id_; }
  std::string_view name() const;
  std::string path() const;

  template <class T> using Entry = ConfiguredNode<T>;

  /// Own object of this node (the branch object or a slot implementation).
  template <class T> T *self() const { return object<T>(id_); }

  template <class T> std::vector<T *> children() const {
    return objects(childNodes<T>());
  }

  /// The subtree below this node (the node itself excluded).
  template <class T> std::vector<T *> collect() const {
    return objects(collectNodes<T>());
  }

  template <class T> std::vector<Entry<T>> childNodes() const {
    std::vector<Entry<T>> result;
    for (Lattice::NodeId child : childrenRaw())
      if (T *found = object<T>(child))
        result.push_back({found, at(child)});
    return result;
  }

  template <class T> std::vector<Entry<T>> collectNodes() const {
    std::vector<Entry<T>> result;
    for (Lattice::NodeId node : collectRaw(Lattice::typeKey<T>()))
      if (node != id_)
        if (T *found = object<T>(node))
          result.push_back({found, at(node)});
    return result;
  }

  /// Visible Context candidates for role T from this node (without pinning a
  /// single candidate).
  template <class T>
  std::vector<T *>
  candidates(std::string_view role = Lattice::typeKey<T>()) const {
    return objects(candidateNodes<T>(role));
  }

  template <class T>
  std::vector<Entry<T>>
  candidateNodes(std::string_view role = Lattice::typeKey<T>()) const {
    std::vector<Entry<T>> result;
    for (const auto &entry : candidatesRaw(role, Lattice::typeKey<T>()))
      result.push_back({static_cast<T *>(entry.object), at(entry.node)});
    return result;
  }

  /// Environment lookup by name, as in composition; nullptr when absent.
  template <class T>
  T *find(std::string_view instance = Lattice::DefaultInstanceName) const {
    return static_cast<T *>(findRaw(Lattice::typeKey<T>(), instance));
  }

  template <class T>
  T &require(std::string_view instance = Lattice::DefaultInstanceName) const {
    if (T *found = find<T>(instance))
      return *found;
    throw Lattice::Exception<NodeConfigure>(
        "'{}' named '{}' not found from node #{}", Lattice::typeKey<T>(),
        instance, id_);
  }

  /// Current Context choice for this node: nullptr when missing, error when
  /// ambiguous.
  template <class T>
  T *focus(std::string_view role = Lattice::typeKey<T>()) const {
    return static_cast<T *>(focusRaw(role, Lattice::typeKey<T>()));
  }

  /// Node of the current Context choice: InvalidNodeId when missing, error when
  /// ambiguous.
  template <class T>
  Lattice::NodeId focusId(std::string_view role = Lattice::typeKey<T>()) const {
    return focusIdRaw(role, Lattice::typeKey<T>());
  }

  /// Nearest ancestor whose own object provides T.
  template <class T> T &owner() const {
    return *static_cast<T *>(ownerRaw(Lattice::typeKey<T>()));
  }

private:
  NodeConfigure at(Lattice::NodeId node) const {
    return {node, *nodeSystem_, observer_};
  }

  /// The constructed, active object of `node` as T, or nullptr.
  template <class T> T *object(Lattice::NodeId node) const {
    return static_cast<T *>(objectRaw(node, Lattice::typeKey<T>()));
  }

  template <class T>
  static std::vector<T *> objects(const std::vector<Entry<T>> &entries) {
    std::vector<T *> result;
    result.reserve(entries.size());
    for (const auto &entry : entries)
      result.push_back(entry.object);
    return result;
  }

  void *objectRaw(Lattice::NodeId node, std::string_view typeKey) const;
  std::vector<Lattice::NodeId> childrenRaw() const;
  std::vector<Lattice::NodeId> collectRaw(std::string_view typeKey) const;
  std::vector<Lattice::detail::ObservedObject>
  candidatesRaw(std::string_view role, std::string_view typeKey) const;
  void *findRaw(std::string_view typeKey, std::string_view instance) const;
  void *focusRaw(std::string_view role, std::string_view typeKey) const;
  Lattice::NodeId focusIdRaw(std::string_view role,
                             std::string_view typeKey) const;
  void *ownerRaw(std::string_view typeKey) const;
};

/// An object of the tree together with the configure view of its node.
template <class T> struct ConfiguredNode {
  T *object;
  NodeConfigure node;
};

namespace Lattice {

template <class T>
template <auto Compose>
uint32_t Slot<T>::compose(::NodeBuild &branch) {
  auto result = Compose(branch);
  if (detail::RuntimeAccess::of(result) != &branch.nodeSystem_)
    throw Exception<Slot>(
        "Composition must return an object from this runtime");
  using Object = std::remove_pointer_t<decltype(result.get())>;
  if constexpr (!std::is_same_v<Object, T>)
    branch.template ensureObject<Object, T>();
  if constexpr (requires { result.ref(); })
    detail::resolveHandle(result.ref(), *detail::RuntimeAccess::of(result));
  else
    detail::resolveHandle(result, *detail::RuntimeAccess::of(result));
  return result.id();
}

template <class T> template <class U> void Focus<T>::set(const Ref<U> &target) {
  if (!valid())
    throw Exception<Focus>("Focus scope has expired or is retiring");
  detail::resolveHandle(target, *runtime_);
  setNode(target.id(), typeKey<T>());
}

template <class T>
template <class U, class F>
void Focus<T>::onChange(const Ref<U> &owner, F callback) const {
  if (!valid())
    throw Exception<Focus>("Focus scope has expired or is retiring");
  detail::resolveHandle(owner, *runtime_);
  static_assert(std::is_invocable_v<F &, U &, const Focus<T> &>,
                "callback(owner&, const Focus&)");
  observeRaw(owner.id(), owner.generation(),
             [focus = *this, owner, callback = std::move(callback)]() mutable {
               callback(*owner, focus);
             });
}

template <class T> Ref<T> ObjectBuild<T>::ref() const {
  auto *runtime = detail::RuntimeAccess::of(static_cast<const Ref<T> &>(*this));
  if (!runtime)
    throw Exception<ObjectBuild>("Object builder was moved from");
  detail::resolveHandle(static_cast<const Ref<T> &>(*this), *runtime);
  return static_cast<const Ref<T> &>(*this);
}

namespace detail {

// Register a method of a live object as an action owned by that object's node.
// A leading ActionContext& parameter receives the invocation context.
template <bool Global, class T, class Member, class... Args>
ExportId objectAction(Ref<T> object, std::string_view name, Member member,
                      ArgumentNames<exportedArguments<Args...>> names) {
  ::NodeBuild node{object.id(), *detail::RuntimeAccess::of(object)};
  const auto add = [&]<class... Exported>(auto callback) {
    if constexpr (Global)
      return node.template globalAction<Exported...>(name, std::move(callback),
                                                     names);
    else
      return node.template action<Exported...>(name, std::move(callback),
                                               names);
  };
  if constexpr (leadingContext<Args...>) {
    return [&]<class Context, class... Rest>(
               std::type_identity<void(Context, Rest...)>) {
      return add.template operator()<Rest...>(
          [object, member](ActionContext &context, Rest... args) {
            return std::invoke(member, *object, context,
                               std::forward<Rest>(args)...);
          });
    }(std::type_identity<void(Args...)>{});
  } else {
    return add.template operator()<Args...>([object, member](Args... args) {
      return std::invoke(member, *object, std::forward<Args>(args)...);
    });
  }
}

} // namespace detail

template <class T>
template <class Field, class Owner>
  requires(!std::is_function_v<Field>)
ParamBuild<Field> ObjectBuild<T>::param(std::string_view name,
                                        Field Owner::*member) {
  auto object = ref();
  return ::NodeBuild{object.id(), *detail::RuntimeAccess::of(object)}.param(
      name, (*object).*member);
}

template <class T>
template <class Field>
ParamBuild<Field> ObjectBuild<T>::param(std::string_view name, Field &value) {
  auto object = ref();
  return ::NodeBuild{object.id(), *detail::RuntimeAccess::of(object)}.param(
      name, value);
}

template <class T>
template <class Field, class Owner, class Setter>
  requires(!std::is_function_v<Field>)
ParamBuild<Field> ObjectBuild<T>::param(std::string_view name,
                                        Field Owner::*member, Setter &&setter) {
  using Apply = std::decay_t<Setter>;
  static_assert(std::is_invocable_v<Apply &, T &, const Field &>,
                "A param setter takes (T&, const Field&): a method of the "
                "object or a callable");
  static_assert(
      std::is_same_v<std::invoke_result_t<Apply &, T &, const Field &>,
                     ParamResult>,
      "A param setter returns ParamResult: apply the value or refuse it");
  auto build = param(name, member);
  T *object = &*ref();
  build.setter([object, apply = Apply(std::forward<Setter>(setter))](
                   const Field &value) mutable {
    return std::invoke(apply, *object, value);
  });
  return build;
}

template <class T>
template <class Result, class Owner, bool Noexcept>
ParamBuild<std::remove_cvref_t<Result>>
ObjectBuild<T>::param(std::string_view name,
                      Result (Owner::*getter)() const noexcept(Noexcept)) {
  using ValueT = std::remove_cvref_t<Result>;
  auto object = ref();
  T *ptr = object.get();
  return ::NodeBuild{object.id(), *detail::RuntimeAccess::of(object)}.param(
      name, [ptr, getter]() -> ValueT { return std::invoke(getter, *ptr); });
}

template <class T>
template <class Result, class Owner, bool Noexcept, class Setter>
ParamBuild<std::remove_cvref_t<Result>>
ObjectBuild<T>::param(std::string_view name,
                      Result (Owner::*getter)() const noexcept(Noexcept),
                      Setter &&setter) {
  using ValueT = std::remove_cvref_t<Result>;
  using Apply = std::decay_t<Setter>;
  static_assert(
      std::is_invocable_r_v<ParamResult, Apply &, T &, const ValueT &>,
      "A param setter takes (T&, const Value&) and returns ParamResult");
  auto object = ref();
  T *ptr = object.get();
  return ::NodeBuild{object.id(), *detail::RuntimeAccess::of(object)}.param(
      name, [ptr, getter]() -> ValueT { return std::invoke(getter, *ptr); },
      [ptr, apply = Apply(std::forward<Setter>(setter))](
          const ValueT &value) mutable -> ParamResult {
        return std::invoke(apply, *ptr, value);
      });
}

template <class T>
template <class Result, class Owner, bool Noexcept, class Setter, class Options>
ParamBuild<std::remove_cvref_t<Result>>
ObjectBuild<T>::param(std::string_view name,
                      Result (Owner::*getter)() const noexcept(Noexcept),
                      Setter &&setter, Options &&options) {
  using ValueT = std::remove_cvref_t<Result>;
  using Apply = std::decay_t<Setter>;
  using Opt = std::decay_t<Options>;
  static_assert(
      std::is_invocable_r_v<ParamResult, Apply &, T &, const ValueT &>,
      "A param setter takes (T&, const Value&) and returns ParamResult");
  static_assert(std::is_invocable_r_v<std::vector<ValueT>, Opt &, const T &>,
                "A param options callback takes (const T&) and returns "
                "std::vector<Value>");
  auto object = ref();
  T *ptr = object.get();
  return ::NodeBuild{object.id(), *detail::RuntimeAccess::of(object)}.param(
      name, [ptr, getter]() -> ValueT { return std::invoke(getter, *ptr); },
      [ptr, apply = Apply(std::forward<Setter>(setter))](
          const ValueT &value) mutable -> ParamResult {
        return std::invoke(apply, *ptr, value);
      },
      [ptr, opt = Opt(std::forward<Options>(options))]() mutable {
        return std::invoke(opt, static_cast<const T &>(*ptr));
      });
}

template <class T>
template <class Getter>
  requires(!std::is_member_pointer_v<std::decay_t<Getter>> &&
           std::is_invocable_v<std::decay_t<Getter> &, const T &>)
auto ObjectBuild<T>::param(std::string_view name, Getter &&getter) {
  using Get = std::decay_t<Getter>;
  using ValueT = std::remove_cvref_t<std::invoke_result_t<Get &, const T &>>;
  auto object = ref();
  T *ptr = object.get();
  return ::NodeBuild{object.id(), *detail::RuntimeAccess::of(object)}.param(
      name, [ptr, get = Get(std::forward<Getter>(getter))]() mutable -> ValueT {
        return std::invoke(get, static_cast<const T &>(*ptr));
      });
}

template <class T>
template <class Getter, class Setter>
  requires(!std::is_member_pointer_v<std::decay_t<Getter>> &&
           std::is_invocable_v<std::decay_t<Getter> &, const T &>)
auto ObjectBuild<T>::param(std::string_view name, Getter &&getter,
                           Setter &&setter) {
  using Get = std::decay_t<Getter>;
  using Apply = std::decay_t<Setter>;
  using ValueT = std::remove_cvref_t<std::invoke_result_t<Get &, const T &>>;
  static_assert(
      std::is_invocable_r_v<ParamResult, Apply &, T &, const ValueT &>,
      "A param setter takes (T&, const Value&) and returns ParamResult");
  auto object = ref();
  T *ptr = object.get();
  return ::NodeBuild{object.id(), *detail::RuntimeAccess::of(object)}.param(
      name,
      [ptr, get = Get(std::forward<Getter>(getter))]() mutable -> ValueT {
        return std::invoke(get, static_cast<const T &>(*ptr));
      },
      [ptr, apply = Apply(std::forward<Setter>(setter))](
          const ValueT &value) mutable -> ParamResult {
        return std::invoke(apply, *ptr, value);
      });
}

template <class T>
template <class Getter, class Setter, class Options>
  requires(!std::is_member_pointer_v<std::decay_t<Getter>> &&
           std::is_invocable_v<std::decay_t<Getter> &, const T &>)
auto ObjectBuild<T>::param(std::string_view name, Getter &&getter,
                           Setter &&setter, Options &&options) {
  using Get = std::decay_t<Getter>;
  using Apply = std::decay_t<Setter>;
  using Opt = std::decay_t<Options>;
  using ValueT = std::remove_cvref_t<std::invoke_result_t<Get &, const T &>>;
  static_assert(
      std::is_invocable_r_v<ParamResult, Apply &, T &, const ValueT &>,
      "A param setter takes (T&, const Value&) and returns ParamResult");
  static_assert(std::is_invocable_r_v<std::vector<ValueT>, Opt &, const T &>,
                "A param options callback takes (const T&) and returns "
                "std::vector<Value>");
  auto object = ref();
  T *ptr = object.get();
  return ::NodeBuild{object.id(), *detail::RuntimeAccess::of(object)}.param(
      name,
      [ptr, get = Get(std::forward<Getter>(getter))]() mutable -> ValueT {
        return std::invoke(get, static_cast<const T &>(*ptr));
      },
      [ptr, apply = Apply(std::forward<Setter>(setter))](
          const ValueT &value) mutable -> ParamResult {
        return std::invoke(apply, *ptr, value);
      },
      [ptr, opt = Opt(std::forward<Options>(options))]() mutable {
        return std::invoke(opt, static_cast<const T &>(*ptr));
      });
}

template <class T>
template <class Queue>
void ObjectBuild<T>::executeOn(const Ref<Queue> &queue) {
  auto object = ref();
  const Ref<Queue> target = queue;
  auto *runtime = detail::RuntimeAccess::of(object);
  detail::resolveHandle(target, *runtime);
  // The object's exports run through the queue: it must outlive them.
  detail::retainDependency(*runtime, object.id(), target.id());
  Queue *commands = target.get();
  std::function<void(std::function<void()>)> post;
  if constexpr (requires(std::function<void()> work) {
                  commands->post(std::move(work));
                })
    post = [commands](std::function<void()> work) {
      commands->post(std::move(work));
    };
  ::NodeBuild::executeOnRaw(
      *runtime, object.id(),
      [commands](const std::function<void()> &work) {
        commands->call([&work] { work(); });
      },
      std::move(post));
}

template <class T>
template <class Owner, class Result, class... Args>
ExportId ObjectBuild<T>::action(
    std::string_view name, Result (Owner::*member)(Args...),
    ArgumentNames<detail::exportedArguments<Args...>> names) {
  return detail::objectAction<false, T, decltype(member), Args...>(
      ref(), name, member, names);
}

template <class T>
template <class Owner, class Result, class... Args>
ExportId ObjectBuild<T>::action(
    std::string_view name, Result (Owner::*member)(Args...) const,
    ArgumentNames<detail::exportedArguments<Args...>> names) {
  return detail::objectAction<false, T, decltype(member), Args...>(
      ref(), name, member, names);
}

template <class T>
template <class... Args, class F>
  requires(!std::is_member_function_pointer_v<std::decay_t<F>>)
ExportId ObjectBuild<T>::action(std::string_view name, F &&callback,
                                ArgumentNames<sizeof...(Args)> names) {
  auto object = ref();
  ::NodeBuild node{object.id(), *detail::RuntimeAccess::of(object)};
  if constexpr (std::is_invocable_v<F &, T &, ActionContext &, Args...>)
    return node.template action<Args...>(
        name,
        [object, callback = std::forward<F>(callback)](ActionContext &context,
                                                       Args... args) mutable {
          std::invoke(callback, *object, context, std::forward<Args>(args)...);
        },
        names);
  else {
    static_assert(
        std::is_invocable_v<F &, T &, Args...>,
        "Object action callback must accept (T&, [ActionContext&,] Args...)");
    return node.template action<Args...>(
        name,
        [object, callback = std::forward<F>(callback)](Args... args) mutable {
          std::invoke(callback, *object, std::forward<Args>(args)...);
        },
        names);
  }
}

template <class T>
template <class Owner, class Result, class... Args>
ExportId ObjectBuild<T>::globalAction(
    std::string_view name, Result (Owner::*member)(Args...),
    ArgumentNames<detail::exportedArguments<Args...>> names) {
  return detail::objectAction<true, T, decltype(member), Args...>(
      ref(), name, member, names);
}

template <class T>
template <class Owner, class Result, class... Args>
ExportId ObjectBuild<T>::globalAction(
    std::string_view name, Result (Owner::*member)(Args...) const,
    ArgumentNames<detail::exportedArguments<Args...>> names) {
  return detail::objectAction<true, T, decltype(member), Args...>(
      ref(), name, member, names);
}

template <class T>
template <class F>
void ObjectBuild<T>::onMaintain(F &&callback) {
  static_assert(std::is_invocable_r_v<void, F &, T &>);
  auto object = ref();
  ::NodeBuild::onMaintainRaw(
      *detail::RuntimeAccess::of(object), object.id(),
      [callback = std::forward<F>(callback)](void *ptr) mutable {
        std::invoke(callback, *static_cast<T *>(ptr));
      });
}

template <class T>
template <class F>
void ObjectBuild<T>::onRetire(F &&callback) {
  static_assert(std::is_invocable_r_v<void, F &, T &>);
  auto object = ref();
  ::NodeBuild::onRetireRaw(
      *detail::RuntimeAccess::of(object), object.id(),
      [callback = std::forward<F>(callback)](void *ptr) mutable {
        std::invoke(callback, *static_cast<T *>(ptr));
      });
}

template <class T>
template <class F>
void ObjectBuild<T>::readyToDestroy(F &&callback) {
  static_assert(std::is_invocable_r_v<bool, F &, const T &>);
  auto object = ref();
  ::NodeBuild::readyToDestroyRaw(
      *detail::RuntimeAccess::of(object), object.id(),
      [callback = std::forward<F>(callback)](const void *ptr) mutable {
        return static_cast<bool>(
            std::invoke(callback, *static_cast<const T *>(ptr)));
      });
}

template <class T> void ObjectBuild<T>::status(const Status &status) {
  auto object = ref();
  ::NodeBuild::bindStatusRaw(*detail::RuntimeAccess::of(object), object.id(),
                             status);
}

template <class T>
template <class Run, class Stop>
void ObjectBuild<T>::service(Run run, Stop stop, ::ServiceLaunch launch) {
  static_assert(
      std::is_invocable_v<Run &, T &> ||
          std::is_invocable_v<Run &, T &, const ServiceRunner::Idle &>,
      "Service run must accept (T&) or (T&, const std::function<void()>& "
      "idle)");
  static_assert(std::is_invocable_v<Stop &, T &>,
                "Service stop must accept (T&)");
  auto object = ref();
  std::function<void(const ServiceRunner::Idle &)> runService;
  if constexpr (std::is_invocable_v<Run &, T &, const ServiceRunner::Idle &>)
    runService = [object, run](const ServiceRunner::Idle &idle) mutable {
      std::invoke(run, *object, idle);
    };
  else
    runService = [object, run](const ServiceRunner::Idle &) mutable {
      std::invoke(run, *object);
    };
  std::function<void()> stopService = [object, stop]() mutable {
    std::invoke(stop, *object);
  };

  auto *runtime = detail::RuntimeAccess::of(object);
  ::NodeBuild::bindServiceRaw(*runtime, object.id(), std::move(runService),
                              std::move(stopService), launch);
}

} // namespace Lattice
