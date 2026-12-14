#pragma once

#include <functional>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/ExportTypes.hpp>
#include <Lattice/kernel/Visibility.hpp>

namespace Lattice {
class NodeSystem;
}

class LT_API ExportsView {
  Lattice::NodeSystem *nodeSystem_ = nullptr;

public:
  class LT_API AvailableExports {
  public:
    class LT_API Iterator {
    public:
      using iterator_category = std::input_iterator_tag;
      using value_type = Lattice::VisibleExport;
      using difference_type = std::ptrdiff_t;
      using pointer = const value_type *;
      using reference = const value_type &;

      Iterator() = default;

      reference operator*() const noexcept { return current_; }
      pointer operator->() const noexcept { return &current_; }

      Iterator &operator++() {
        advance();
        return *this;
      }

      Iterator operator++(int) {
        Iterator previous = *this;
        ++*this;
        return previous;
      }

      friend bool operator==(const Iterator &iterator,
                             std::default_sentinel_t) noexcept {
        return iterator.current_.role == Lattice::InvalidRoleId;
      }

    private:
      friend class AvailableExports;

      Iterator(Lattice::NodeSystem *nodeSystem, Lattice::NodeId from);
      void advance();

      Lattice::NodeSystem *nodeSystem_ = nullptr;
      Lattice::ContextScopeId scope_ = Lattice::InvalidContextScopeId;
      Lattice::ContextScopeId rootScope_ = Lattice::InvalidContextScopeId;
      Lattice::RoleId nextRole_ = 0;
      Lattice::VisibleExport current_;
    };

    Iterator begin() const { return Iterator{nodeSystem_, from_}; }
    std::default_sentinel_t end() const noexcept { return {}; }

  private:
    friend class ExportsView;

    AvailableExports(Lattice::NodeSystem *nodeSystem, Lattice::NodeId from)
        : nodeSystem_(nodeSystem), from_(from) {}

    Lattice::NodeSystem *nodeSystem_ = nullptr;
    Lattice::NodeId from_ = Lattice::InvalidNodeId;
  };

  ExportsView() = default;
  explicit ExportsView(Lattice::NodeSystem &nodeSystem)
      : nodeSystem_(&nodeSystem) {}

  /// A write as tools give it: a string `&name` links the param to another
  /// export, `\&` is a literal ampersand.
  Lattice::ParamResult set(const Lattice::ResolvedExport &target,
                           const Lattice::Value &value) const;

  /// Link an export to another one of the same kind by name: an export of its
  /// own node, a path from the tree's root (`/Graphics/main/rebuild`; a segment
  /// is a node's name, or as the tree shows it: the type of a nameless node —
  /// `/Theme/palette/acc` —, `Type:name`) or a name Context resolves from its
  /// node.
  Lattice::ParamResult link(Lattice::ExportId id, std::string_view name) const;

  /// The link of an export (target and name; a broken one has no target), or
  /// nullptr.
  const Lattice::ExportLink *link(Lattice::ExportId id) const;

  bool allowsAliases(Lattice::NodeId owner) const noexcept;
  bool isAlias(Lattice::ExportId id) const noexcept;
  Lattice::ParamResult
  addAlias(Lattice::NodeId owner, std::string_view name,
           std::string_view targetPath,
           std::span<const Lattice::Value> boundArgs = {}) const;
  void removeAlias(Lattice::ExportId id) const;

  /// Choices that pending branches wait for: write `param` to make one.
  std::vector<Lattice::PendingChoice> pending() const;

  /// Rules of a param (range, choices, length, own setter, locked); empty when
  /// it has none.
  Lattice::ParamRules rules(Lattice::ExportId id) const;

  uint16_t unit(Lattice::ExportId id) const noexcept;
  std::string_view unitSymbol(uint16_t unitId) const noexcept;
  std::string_view unitSymbol(Lattice::ExportId id) const noexcept;
  uint16_t unitCount() const noexcept;
  uint16_t internUnit(std::string_view symbol) const;
  void setUnit(Lattice::ExportId id, uint16_t unitId) const;
  void setUnit(Lattice::ExportId id, std::string_view symbol) const;

  bool locked(Lattice::ExportId id) const noexcept;
  Lattice::ParamResult setLocked(Lattice::ExportId id, bool value) const;

  /// Override a declared numeric range, optionally applying a numeric value in
  /// the same operation.
  Lattice::ParamResult
  setRange(Lattice::ExportId id, const Lattice::ParamRange &range,
           const std::optional<Lattice::Value> &value = {}) const;

  /// Restore the range declared in composition, optionally with an accompanying
  /// numeric value.
  Lattice::ParamResult
  resetRange(Lattice::ExportId id,
             const std::optional<Lattice::Value> &value = {}) const;

  std::optional<Lattice::ParamRange> rangeOverride(Lattice::ExportId id) const;

  // Removes an explicit edit from observers; does not restore object state.
  void reset(const Lattice::ResolvedExport &target) const;

  bool exists() const noexcept { return nodeSystem_ != nullptr; }
  explicit operator bool() const noexcept { return exists(); }

  Lattice::RoleId role(std::string_view name) const;
  Lattice::ResolvedExport resolve(Lattice::RoleId role) const;
  Lattice::ResolvedExport resolve(Lattice::RoleId role,
                                  Lattice::NodeId from) const;

  /// By id alone: an id names one export, no Context role is involved.
  Lattice::ResolvedExport resolveExport(Lattice::ExportId id) const;
  Lattice::ResolvedExport resolveExport(Lattice::ExportId id,
                                        Lattice::NodeId from) const;

  AvailableExports available(Lattice::NodeId from) const {
    return AvailableExports{nodeSystem_, from};
  }

  /// Exports owned by one node; for listing a subtree's params and actions.
  std::vector<Lattice::ExportId> owned(Lattice::NodeId node) const;

  Lattice::ExportId find(Lattice::NodeId owner, std::string_view name) const;
  Lattice::NodeId owner(Lattice::ExportId id) const;
  Lattice::ExportId size() const noexcept;

  uint64_t observeParameters(
      std::function<void(Lattice::ExportId, Lattice::ParamChange)> callback)
      const;
  void unobserveParameters(uint64_t token) const;

  void invoke(Lattice::ExportId id, Lattice::ActionContext &context,
              std::span<const Lattice::Value> arguments = {}) const;

  std::optional<Lattice::ExportKind> kind(Lattice::ExportId id) const;
  std::optional<Lattice::Value> value(Lattice::ExportId id) const;
  std::span<const Lattice::Value> argumentTypes(Lattice::ExportId id) const;
  std::span<const std::string> argumentNames(Lattice::ExportId id) const;
  size_t requiredArguments(Lattice::ExportId id) const;

  /// Whether the export is visible by name from the root scope (declared
  /// global).
  bool global(Lattice::ExportId id) const;

  std::string_view name(const Lattice::VisibleExport &entry) const;
  std::string_view name(Lattice::ExportId id) const;
  std::optional<Lattice::ExportKind>
  kind(const Lattice::VisibleExport &entry) const;
  std::optional<Lattice::Value>
  value(const Lattice::VisibleExport &entry) const;
  std::span<const Lattice::Value>
  argumentTypes(const Lattice::VisibleExport &entry) const;
  std::span<const std::string>
  argumentNames(const Lattice::VisibleExport &entry) const;
  size_t requiredArguments(const Lattice::VisibleExport &entry) const;
  std::span<const Lattice::NodeId>
  candidates(const Lattice::VisibleExport &entry) const;

  /// The param that chooses among an ambiguous entry's candidates, if there is
  /// one.
  Lattice::ExportId choice(const Lattice::VisibleExport &entry) const;

  /// The export a link names; an ambiguous name leaves the paths of its
  /// candidates.
  Lattice::ExportId findLinked(Lattice::NodeId owner, std::string_view name,
                               std::vector<std::string> &candidates) const;

  /// Like `findLinked`, additionally recognizing `.x/.y/.z/.w` vector component
  /// suffixes when the full name is not an export of its own.
  Lattice::ExportId findLinked(Lattice::NodeId owner, std::string_view name,
                               std::vector<std::string> &candidates,
                               int8_t &component) const;

private:
  Lattice::ParamResult
  changeRange(Lattice::ExportId id,
              const std::optional<Lattice::ParamRange> &range,
              const std::optional<Lattice::Value> &value) const;
  std::string pathSegment(Lattice::NodeId id) const;
  std::string path(Lattice::NodeId node) const;
  Lattice::ResolvedExport resolveOwner(Lattice::RoleId role,
                                       Lattice::NodeId owner) const;
};
