#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/Visibility.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

/// Exact numeric bounds, in the same Value type as the parameter.
using ParamRange = std::array<Value, 2>;

struct ParamSnapshot {
  Value value;
  std::optional<std::string> link;
  std::optional<ParamRange> rangeOverride;
};

struct ParamMutation {
  ExportId id = InvalidExportId;
  NodeId owner = InvalidNodeId;
  uint64_t ownerGeneration = 0;
  std::string exportName;
  ParamSnapshot before;
  ParamSnapshot after;
  bool rangeChanged = false;
  bool linkChanged = false;
};

struct TreeMoveMutation {
  NodeId node = InvalidNodeId;
  uint64_t generation = 0;
  NodeId oldParent = InvalidNodeId;
  uint64_t oldParentGeneration = 0;
  NodeId oldBefore = InvalidNodeId;
  uint64_t oldBeforeGeneration = 0;
  NodeId newParent = InvalidNodeId;
  uint64_t newParentGeneration = 0;
  NodeId newBefore = InvalidNodeId;
  uint64_t newBeforeGeneration = 0;
};

struct TableCellMutation {
  NodeId node = InvalidNodeId;
  uint64_t generation = 0;
  int64_t row = 0;
  std::string column;
  Value before;
  Value after;
};

struct CustomMutation {
  NodeId owner = InvalidNodeId;
  uint64_t generation = 0;
  std::string category;
  std::string label;
  std::function<bool()> undo;
  std::function<bool()> redo;
};

struct GroupBegin {
  std::string label;
  std::string category;
  std::string coalesceKey;
};

struct GroupCommit {};

struct GroupCancel {};

using MutationEvent =
    std::variant<ParamMutation, TreeMoveMutation, TableCellMutation,
                 CustomMutation, GroupBegin, GroupCommit, GroupCancel>;

/**
 * Runtime mutation hook and transaction boundaries, with zero policy or history
 * storage.
 *
 * When no observer is registered (or recording is suppressed), parameter writes
 * skip pre/post snapshotting altogether.
 */
class LT_API Mutations {
public:
  using Observer = std::function<void(const MutationEvent &)>;

  class LT_API GroupScope {
  public:
    GroupScope() = default;
    GroupScope(const GroupScope &) = delete;
    GroupScope &operator=(const GroupScope &) = delete;
    GroupScope(GroupScope &&other) noexcept;
    GroupScope &operator=(GroupScope &&other) noexcept;
    ~GroupScope();

    void commit();
    void cancel();
    explicit operator bool() const noexcept { return active_; }

  private:
    friend class Mutations;
    GroupScope(Mutations *mutations, std::string label, std::string category,
               std::string coalesceKey);

    Mutations *mutations_ = nullptr;
    bool active_ = false;
  };

  class LT_API SuppressScope {
  public:
    SuppressScope() = default;
    SuppressScope(const SuppressScope &) = delete;
    SuppressScope &operator=(const SuppressScope &) = delete;
    SuppressScope(SuppressScope &&other) noexcept;
    SuppressScope &operator=(SuppressScope &&other) noexcept;
    ~SuppressScope();

    void release() noexcept;
    explicit operator bool() const noexcept { return mutations_ != nullptr; }

  private:
    friend class Mutations;
    explicit SuppressScope(Mutations *mutations) noexcept;

    Mutations *mutations_ = nullptr;
  };

  Mutations() = default;
  Mutations(const Mutations &) = delete;
  Mutations &operator=(const Mutations &) = delete;

  uint64_t observe(Observer callback);
  void unobserve(uint64_t token);

  bool recording() const noexcept {
    return activeObservers_ > 0 && suppressDepth_ == 0;
  }
  void emit(const MutationEvent &event);

  void beginGroup(std::string label, std::string category = {},
                  std::string coalesceKey = {});
  void commitGroup();
  void cancelGroup();
  void record(CustomMutation mutation);

  GroupScope group(std::string label, std::string category = {},
                   std::string coalesceKey = {});
  SuppressScope suppress() noexcept;

  void bindRecordingFlag(bool *flag) noexcept;

private:
  struct Observation {
    uint64_t token = 0;
    std::unique_ptr<Observer> callback;
  };

  void syncRecordingFlag() noexcept;

  std::vector<Observation> observers_;
  std::vector<std::unique_ptr<Observer>> unobserved_;
  uint32_t notifying_ = 0;
  size_t activeObservers_ = 0;
  uint64_t nextObserver_ = 1;
  uint32_t suppressDepth_ = 0;
  std::vector<bool *> recordingFlags_;
};

/// Non-owning infrastructure handle to runtime mutation scopes and custom
/// mutation recording.
class LT_API MutationsView {
public:
  MutationsView() = default;
  explicit MutationsView(Mutations &mutations) noexcept
      : mutations_(&mutations) {}

  bool exists() const noexcept { return mutations_ != nullptr; }
  explicit operator bool() const noexcept { return exists(); }

  bool recording() const noexcept {
    return mutations_ && mutations_->recording();
  }
  uint64_t observe(Mutations::Observer callback) const {
    return mutations_ ? mutations_->observe(std::move(callback)) : 0;
  }
  void unobserve(uint64_t token) const {
    if (mutations_)
      mutations_->unobserve(token);
  }
  void beginGroup(std::string label, std::string category = {},
                  std::string coalesceKey = {}) const {
    if (mutations_)
      mutations_->beginGroup(std::move(label), std::move(category),
                             std::move(coalesceKey));
  }
  void commitGroup() const {
    if (mutations_)
      mutations_->commitGroup();
  }
  void cancelGroup() const {
    if (mutations_)
      mutations_->cancelGroup();
  }
  Mutations::GroupScope group(std::string label, std::string category = {},
                              std::string coalesceKey = {}) const {
    return mutations_ ? mutations_->group(std::move(label), std::move(category),
                                          std::move(coalesceKey))
                      : Mutations::GroupScope{};
  }
  Mutations::SuppressScope suppress() const noexcept {
    return mutations_ ? mutations_->suppress() : Mutations::SuppressScope{};
  }
  void record(CustomMutation mutation) const {
    if (mutations_)
      mutations_->record(std::move(mutation));
  }

private:
  Mutations *mutations_ = nullptr;
};

} // namespace Lattice
