#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/Mutations.hpp>
#include <Lattice/kernel/Visibility.hpp>
#include <lattice-tools/Exception.hpp>
#include <lattice-tools/Param.hpp>
#include <lattice-tools/TypeName.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

enum class ExportKind : uint8_t { Param, Action };

struct Param {
  void *object = nullptr;
  Value (*get)(const void *) = nullptr;
  ParamResult (*set)(void *, const Value &) = nullptr;
};

/**
 * Non-owning reference to a structured action result.
 *
 * The referenced object must remain alive until the caller has consumed the
 * ActionContext output.
 */
class ActionView {
public:
  template <typename T>
  explicit ActionView(T &object) noexcept
      : object_(&object), type_(typeKey<std::remove_cvref_t<T>>()) {}

  std::string_view type() const noexcept { return type_; }

  template <typename T> bool is() const noexcept {
    return type_ == typeKey<std::remove_cvref_t<T>>();
  }

  template <typename T> const std::remove_cvref_t<T> &as() const {
    using View = std::remove_cvref_t<T>;
    if (!is<View>())
      throw Exception<ActionView>("View contains '{}', requested '{}'", type_,
                                  typeKey<View>());
    return *static_cast<const View *>(object_);
  }

private:
  const void *object_ = nullptr;
  std::string_view type_;
};

using ActionOutput = std::variant<Value, ActionView>;

class ActionContext {
public:
  explicit ActionContext(NodeId node = InvalidNodeId) : node_(node) {}

  NodeId node() const noexcept { return node_; }
  void setNode(NodeId node) noexcept { node_ = node; }

  void emit(Value value) { output_.emplace_back(std::move(value)); }

  template <typename T> void present(const T &view) {
    output_.emplace_back(std::in_place_type<ActionView>, view);
  }

  template <typename T> void present(const T &&) = delete;

  void recordMutation(MutationEvent event) {
    mutations_.push_back(std::move(event));
  }

  std::span<const ActionOutput> output() const noexcept { return output_; }

private:
  friend class Exports;

  std::vector<MutationEvent> takeMutations() noexcept {
    return std::exchange(mutations_, {});
  }

  NodeId node_ = InvalidNodeId;
  std::vector<ActionOutput> output_;
  std::vector<MutationEvent> mutations_;
};

struct Action {
  std::function<void(ActionContext &, std::span<const Value>)> invoke;
  std::vector<Value> argumentTypes;
  std::vector<std::string> argumentNames;
  size_t requiredArguments = 0;
};

/// The names of an action's arguments, one per argument: tools show them, not
/// the types.
template <size_t N> struct ArgumentNames {
  std::array<std::string_view, N> names{};
  ArgumentNames()
    requires(N == 0)
  = default;
  template <class... S>
    requires(sizeof...(S) == N && N != 0 &&
             (std::convertible_to<const S &, std::string_view> && ...))
  ArgumentNames(const S &...values) : names{std::string_view(values)...} {}
};

struct Export {
  std::string name;
  NodeId owner = InvalidNodeId;
  uint32_t slot = 0; // index in the params or the actions of Exports, by kind
  ExportKind kind = ExportKind::Param;
  /// A param over functions of its source (accessor): the owner's executor is
  /// not its.
  bool accessor = false;
  /// Has a link or exports following it (ExportLink): writes and calls take the
  /// slow path only then.
  bool linked = false;
  /// A param asking a question (Exports::await) until a value is written.
  bool awaiting = false;
  /// Soft guard: not intended for casual editing (unlockable via setLocked).
  bool locked = false;
  /// Dynamic proxy export forwarding to `ExportLink::target` (owns no slot).
  bool alias = false;
  /// Opaque unit identifier (0 = unitless); interpretation lives outside the
  /// kernel.
  uint16_t unit = 0;
};

/// Set — a write, Link — a link was put (the value is the target's now), Follow
/// — the value came by a link, Lock — locked state toggled, Override —
/// ephemeral startup override (no Set/Link, not persisted).
enum class ParamChange : uint8_t {
  Set,
  Reset,
  Remove,
  Link,
  Follow,
  Range,
  Lock,
  Override
};

/// Where an export points: `scene = &bg`. A broken link (its target is gone)
/// keeps the name and the last value.
struct ExportLink {
  ExportId target = InvalidExportId;
  std::string name;
  int8_t component = -1; // -1 = whole value, 0..3 = .x/.y/.z/.w
  std::vector<Value> boundArgs;
};

struct ResolvedExport {
  ExportId id = InvalidExportId;
  void *object = nullptr;
  Value (*get)(const void *) = nullptr;
  ParamResult (*set)(void *, const Value &) = nullptr;
  void (*invoke)(void *, ActionContext &, std::span<const Value>) = nullptr;
  std::span<const Value> argumentTypes;
  std::span<const std::string> argumentNames;
  size_t requiredArguments = 0;

  explicit operator bool() const noexcept {
    return object || get || set || invoke;
  }
};

struct VisibleExport {
  RoleId role = InvalidRoleId;
  NodeId owner = InvalidNodeId;
  ExportId exportId = InvalidExportId;
  ContextScopeId scope = InvalidContextScopeId;
  ContextResolutionState state{};
  bool global = false;
};

/**
 * Someone needs what is not chosen: an empty slot with several implementations,
 * an ambiguous Context role. The outermost composition catches it: the branch
 * waits for the choice (Choices::pending) and is composed again once it is
 * made.
 */
class LT_API ChoiceRequired : public ExceptionBase {
public:
  ChoiceRequired(NodeId owner, std::string name, ExportId param,
                 std::vector<std::string> options);
  ~ChoiceRequired() override;

  NodeId owner;     // the node whose param makes the choice
  std::string name; // the param's name
  ExportId param;
  std::vector<std::string> options;
};

/// A choice something waits for, as tools show it: a pending branch, or a param
/// that asks.
struct PendingChoice {
  NodeId branch = InvalidNodeId;    // the branch, or the param's owner
  ExportId param = InvalidExportId; // write it to make the choice
  std::string name;
  std::vector<std::string> options;
};

namespace detail {

template <class... Args> inline constexpr bool leadingContext = false;
template <class... Rest>
inline constexpr bool leadingContext<ActionContext &, Rest...> = true;

/// Arguments of a method an action exports: a leading ActionContext& is not
/// one.
template <class... Args>
inline constexpr size_t exportedArguments =
    sizeof...(Args) - (leadingContext<Args...> ? 1 : 0);

} // namespace detail

} // namespace Lattice
