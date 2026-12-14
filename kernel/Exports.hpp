#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include <Lattice/kernel/Compiler.hpp>
#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/ExportTypes.hpp>
#include <Lattice/kernel/Mutations.hpp>
#include <Lattice/kernel/Revision.hpp>
#include <lattice-messages/Messages.hpp>
#include <lattice-tools/Exception.hpp>
#include <lattice-tools/Param.hpp>
#include <lattice-tools/TypeName.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

/// Work on the thread that owns an object's state (its command queue).
struct Executor {
  /// Run work there and return once it is done.
  std::function<void(const std::function<void()> &)> call;
  /// Hand work over without waiting; empty — writes wait like reads.
  std::function<void(std::function<void()>)> post;
  /// Something was posted since the last settle().
  mutable std::atomic<bool> posted = false;
};

/// What a param has beyond a plain field: an owner thread, rules, its own
/// setter.
struct ParamState {
  virtual ~ParamState() = default;
  virtual ParamRules rules() const = 0;
  virtual std::optional<ParamRange> rangeOverride() const { return {}; }
  virtual ParamResult changeRange(const std::optional<ParamRange> &,
                                  const std::optional<Value> &) {
    return reject(ParamError::Range, "parameter has no declared range");
  }
};

namespace detail {

inline std::string_view valueKind(const Value &value) {
  static constexpr std::string_view names[] = {"string", "integer", "number",
                                               "bool",   "vec2",    "vec3",
                                               "vec4",   "array",   "object"};
  return names[value.index()];
}

template <typename T> constexpr std::string_view paramTypeName() {
  if constexpr (std::is_same_v<T, std::string>)
    return "string";
  else if constexpr (std::is_same_v<T, bool>)
    return "bool";
  else if constexpr (std::is_floating_point_v<T>)
    return "number";
  else if constexpr (std::is_integral_v<T>)
    return "integer";
  else
    return typeName<T>();
}

template <typename T>
[[gnu::cold, gnu::noinline]] ParamResult typeMismatch(const Value &value) {
  return reject(ParamError::Type,
                std::format("expected {}, got {} {}", paramTypeName<T>(),
                            valueKind(value), value.toString()));
}

template <typename T>
[[gnu::cold, gnu::noinline]] ParamResult typeMismatch(const Value &value,
                                                      std::string_view reason) {
  return reject(ParamError::Type,
                std::format("expected {}, got {} {}: {}", paramTypeName<T>(),
                            valueKind(value), value.toString(), reason));
}

/// Types Value holds itself: checked by the alternative, no exception on the
/// way.
template <typename T>
constexpr bool BuiltinParam =
    std::is_arithmetic_v<T> || std::is_same_v<T, std::string> ||
    std::is_same_v<T, glm::vec2> || std::is_same_v<T, glm::vec3> ||
    std::is_same_v<T, glm::vec4>;

/// The alternative of Value that holds a T, or nullptr: no throwing path on a
/// hot write.
template <typename T> const auto *held(const Value &value) noexcept {
  const auto &alternatives = static_cast<const Value::variant &>(value);
  if constexpr (std::is_same_v<T, bool>)
    return std::get_if<bool>(&alternatives);
  else if constexpr (std::is_floating_point_v<T>)
    return std::get_if<double>(&alternatives);
  else if constexpr (std::is_integral_v<T>)
    return std::get_if<int64_t>(&alternatives);
  else if constexpr (std::is_same_v<T, std::string>)
    return std::get_if<StringPtr>(&alternatives);
  else
    return std::get_if<T>(&alternatives);
}

template <typename T>
[[gnu::noinline]] ParamResult convertAdapted(T &target, const Value &value) {
  try {
    ParamAdapter<T>::set(target, value);
    return {};
  } catch (const std::exception &error) {
    return typeMismatch<T>(value, error.what());
  }
}

/// A builtin Value → T, or false when the value holds another type.
template <typename T> bool assign(T &target, const Value &value) {
  const auto *alternative = held<T>(value);
  if (!alternative) [[unlikely]]
    return false;
  if constexpr (std::is_same_v<T, std::string>)
    target = **alternative;
  else
    target = static_cast<T>(*alternative);
  return true;
}

/// Value → T for a write; a value of another type is a rejection, not an
/// exception.
template <typename T> ParamResult convert(T &target, const Value &value) {
  if constexpr (BuiltinParam<T>) {
    if (!assign(target, value)) [[unlikely]]
      return typeMismatch<T>(value);
    return {};
  } else {
    return convertAdapted(target, value);
  }
}

template <typename T> struct PlainParam {
  static Value get(const void *object) {
    return ParamAdapter<T>::get(*static_cast<const T *>(object));
  }
  // No buffers here: the canary -fstack-protector-strong would add costs more
  // than the write.
  // No buffers here: the canary -fstack-protector-strong would add costs more
  // than the write.
  [[gnu::no_stack_protector]] static ParamResult set(void *object,
                                                     const Value &value) {
    return convert(*static_cast<T *>(object), value);
  }
};

inline int8_t parseComponentSuffix(std::string_view &name) noexcept {
  if (name.size() < 3 || name[name.size() - 2] != '.')
    return -1;
  switch (name.back()) {
  case 'x':
    name.remove_suffix(2);
    return 0;
  case 'y':
    name.remove_suffix(2);
    return 1;
  case 'z':
    name.remove_suffix(2);
    return 2;
  case 'w':
    name.remove_suffix(2);
    return 3;
  default:
    return -1;
  }
}

inline bool extractComponent(const Value &raw, int8_t component, Value &out,
                             std::string &reason) {
  if (raw.is<glm::vec2>() && component < 2)
    out = Value{static_cast<double>(raw.get<glm::vec2>()[component])};
  else if (raw.is<glm::vec3>() && component < 3)
    out = Value{static_cast<double>(raw.get<glm::vec3>()[component])};
  else if (raw.is<glm::vec4>() && component < 4)
    out = Value{static_cast<double>(raw.get<glm::vec4>()[component])};
  else {
    reason = std::format("{} has no component '.{}'", valueKind(raw),
                         "xyzw"[component]);
    return false;
  }
  return true;
}

inline ParamResult replaceComponent(const Value &vecVal, int8_t component,
                                    const Value &scalar, Value &out) {
  double num = 0.0;
  if (scalar.is<double>())
    num = scalar.get<double>();
  else if (scalar.is<int64_t>())
    num = static_cast<double>(scalar.get<int64_t>());
  else
    return typeMismatch<double>(scalar);
  if (!std::isfinite(num))
    return reject(ParamError::Type, "expected finite number");
  const float f = static_cast<float>(num);
  if (vecVal.is<glm::vec2>() && component >= 0 && component < 2) {
    auto v = vecVal.get<glm::vec2>();
    v[component] = f;
    out = Value{v};
    return {};
  }
  if (vecVal.is<glm::vec3>() && component >= 0 && component < 3) {
    auto v = vecVal.get<glm::vec3>();
    v[component] = f;
    out = Value{v};
    return {};
  }
  if (vecVal.is<glm::vec4>() && component >= 0 && component < 4) {
    auto v = vecVal.get<glm::vec4>();
    v[component] = f;
    out = Value{v};
    return {};
  }
  return reject(ParamError::Type,
                std::format("{} has no component '.{}'", valueKind(vecVal),
                            component >= 0 && component < 4
                                ? std::string_view(&"xyzw"[component], 1)
                                : std::string_view{"?"}));
}

inline bool coerceLinkValue(const Value &raw, int8_t component,
                            size_t destIndex, Value &out, std::string &reason) {
  Value extracted;
  const Value *src = &raw;
  if (component >= 0) {
    if (!extractComponent(raw, component, extracted, reason))
      return false;
    src = &extracted;
  }

  if (src->index() == destIndex) {
    out = *src;
    return true;
  }

  static const size_t intIndex = Value{int64_t{0}}.index();
  static const size_t doubleIndex = Value{0.0}.index();
  static const size_t boolIndex = Value{false}.index();

  if (src->index() == intIndex && destIndex == doubleIndex) {
    out = Value{static_cast<double>(src->get<int64_t>())};
    return true;
  }
  if (src->index() == doubleIndex && destIndex == intIndex) {
    const double d = src->get<double>();
    if (!std::isfinite(d)) {
      reason = "non-finite number cannot convert to integer";
      return false;
    }
    const double rounded = std::round(d);
    if (rounded < -9223372036854775808.0 || rounded >= 9223372036854775808.0) {
      reason = "number out of integer range";
      return false;
    }
    out = Value{static_cast<int64_t>(std::llround(d))};
    return true;
  }
  if (src->index() == boolIndex && destIndex == intIndex) {
    out = Value{int64_t{src->get<bool>() ? 1 : 0}};
    return true;
  }
  if (src->index() == boolIndex && destIndex == doubleIndex) {
    out = Value{src->get<bool>() ? 1.0 : 0.0};
    return true;
  }
  reason = "incompatible types";
  return false;
}

} // namespace detail

/**
 * A param with rules, its own setter or an owner thread.
 *
 * A write converts and checks on the caller's thread; only applying it touches
 * the owner's state. A plain write to an owner thread is handed over without
 * waiting (the queue keeps its order before later reads and calls); one through
 * an own setter waits for its answer.
 */
template <typename T> struct TypedParam final : ParamState {
  static constexpr bool Ordered =
      std::is_arithmetic_v<T> && !std::is_same_v<T, bool>;
  struct NoBounds {};
  using Bounds =
      std::conditional_t<Ordered, std::optional<std::pair<T, T>>, NoBounds>;

  T *field = nullptr;
  const Executor *executor = nullptr;
  LATTICE_NO_UNIQUE_ADDRESS Bounds bounds{};
  LATTICE_NO_UNIQUE_ADDRESS Bounds originalBounds{};
  std::vector<T> choices;
  size_t maxLength = std::numeric_limits<size_t>::max();
  std::function<ParamResult(const T &)> setter;

  bool accepts(const T &value) const {
    if constexpr (Ordered)
      if (bounds && !(value >= bounds->first && value <= bounds->second))
        return false;
    if constexpr (std::equality_comparable<T>)
      if (!acceptsChoice(value))
        return false;
    if constexpr (std::is_same_v<T, std::string>)
      if (value.size() > maxLength)
        return false;
    return true;
  }

  bool acceptsChoice(const T &value) const
    requires std::equality_comparable<T>
  {
    return choices.empty() ||
           std::ranges::find(choices, value) != choices.end();
  }

  /// Why a value the rules do not accept is refused.
  [[gnu::cold, gnu::noinline]] ParamResult refuse(const T &value) const {
    if constexpr (Ordered)
      if (bounds && !(value >= bounds->first && value <= bounds->second))
        return outOfRange(value);
    if constexpr (std::equality_comparable<T>)
      if (!choices.empty() &&
          std::ranges::find(choices, value) == choices.end())
        return notAChoice(value);
    if constexpr (std::is_same_v<T, std::string>)
      if (value.size() > maxLength)
        return tooLong(value);
    return {};
  }

  ParamResult outOfRange(const T &value) const {
    if constexpr (Ordered)
      return reject(ParamError::Range,
                    std::format("{} is outside [{}..{}]", value, bounds->first,
                                bounds->second));
    else
      return {};
  }

  ParamResult notAChoice(const T &value) const {
    std::vector<std::string> expected;
    for (const auto &choice : choices)
      expected.push_back(ParamAdapter<T>::get(choice).toString());
    return reject(ParamError::Choice,
                  std::format("{} is not one of the choices",
                              ParamAdapter<T>::get(value).toString()),
                  0, 0, std::move(expected));
  }

  ParamResult tooLong(const T &value) const {
    if constexpr (std::is_same_v<T, std::string>)
      return reject(
          ParamError::Length,
          std::format("{} characters, at most {}", value.size(), maxLength),
          maxLength, value.size());
    else
      return {};
  }

  ParamResult apply(const T &value) {
    if (setter)
      return setter(value);
    *field = value;
    return {};
  }

  static double shown(T bound) {
    if constexpr (std::is_same_v<T, float>)
      return shortest(bound);
    else
      return static_cast<double>(bound);
  }

  ParamRules rules() const override {
    ParamRules result;
    if constexpr (Ordered)
      if (bounds) {
        result.min = shown(bounds->first);
        result.max = shown(bounds->second);
      }
    for (const auto &choice : choices)
      result.choices.push_back(ParamAdapter<T>::get(choice));
    if (maxLength != std::numeric_limits<size_t>::max())
      result.maxLength = maxLength;
    result.setter = static_cast<bool>(setter);
    return result;
  }

  std::optional<ParamRange> rangeOverride() const override {
    if constexpr (Ordered) {
      if (originalBounds)
        return ParamRange{ParamAdapter<T>::get(bounds->first),
                          ParamAdapter<T>::get(bounds->second)};
    }
    return {};
  }

  ParamResult changeRange(const std::optional<ParamRange> &range,
                          const std::optional<Value> &value) override {
    if constexpr (Ordered)
      return replaceBounds(range, value);
    else
      return ParamState::changeRange(range, value);
  }

  static bool rangeNumber(T &out, const Value &value)
    requires Ordered
  {
    const auto *number = detail::held<T>(value);
    if (!number)
      return false;
    if constexpr (std::is_integral_v<T>)
      if (*number < static_cast<int64_t>(std::numeric_limits<T>::lowest()) ||
          static_cast<uint64_t>(*number < 0 ? 0 : *number) >
              static_cast<uint64_t>(std::numeric_limits<T>::max()))
        return false;
    if constexpr (std::is_floating_point_v<T>)
      if (!std::isfinite(*number) ||
          std::abs(*number) > std::numeric_limits<T>::max())
        return false;
    out = static_cast<T>(*number);
    return true;
  }

  ParamResult replaceBounds(const std::optional<ParamRange> &range,
                            const std::optional<Value> &value)
    requires Ordered
  {
    if (!bounds)
      return ParamState::changeRange(range, value);
    const auto original = originalBounds.value_or(*bounds);
    auto next = original;
    if (range && (!rangeNumber(next.first, (*range)[0]) ||
                  !rangeNumber(next.second, (*range)[1])))
      return reject(ParamError::Type,
                    "range endpoints must have the parameter's numeric type");
    if (!(next.first <= next.second))
      return reject(ParamError::Range, "range minimum exceeds maximum");

    ParamResult result;
    const auto update = [&] {
      T candidate = *field;
      if (value && !rangeNumber(candidate, *value)) {
        result = detail::typeMismatch<T>(*value);
        return;
      }
      if (!(candidate >= next.first && candidate <= next.second)) {
        result = reject(ParamError::Range,
                        std::format("{} is outside [{}..{}]", candidate,
                                    next.first, next.second));
        return;
      }
      if (value && !(result = acceptsChoice(candidate) ? apply(candidate)
                                                       : notAChoice(candidate)))
        return;
      bounds = next;
      originalBounds = next == original ? Bounds{} : Bounds{original};
    };
    if (executor)
      executor->call(update);
    else
      update();
    return result;
  }

  static Value get(const void *object) {
    const auto &self = *static_cast<const TypedParam *>(object);
    if (!self.executor)
      return ParamAdapter<T>::get(*self.field);
    Value result;
    self.executor->call([&] { result = ParamAdapter<T>::get(*self.field); });
    return result;
  }

  [[gnu::no_stack_protector]] static ParamResult set(void *object,
                                                     const Value &value) {
    auto &self = *static_cast<TypedParam *>(object);
    if constexpr (std::is_default_constructible_v<T>) {
      T candidate{};
      if constexpr (detail::BuiltinParam<T>) {
        if (!detail::assign(candidate, value)) [[unlikely]]
          return detail::typeMismatch<T>(value);
      } else {
        if (auto converted = detail::convertAdapted(candidate, value);
            !converted)
          return converted;
      }
      if (!self.accepts(candidate)) [[unlikely]]
        return self.refuse(candidate);
      if (self.executor || self.setter)
        return self.handOver(std::move(candidate));
      *self.field = std::move(candidate);
      return {};
    } else {
      // Nothing to convert into off the owner's thread: the write runs there
      // whole.
      ParamResult result;
      auto write = [&] { result = detail::convert(*self.field, value); };
      if (self.executor)
        self.executor->call(write);
      else
        write();
      return result;
    }
  }

  /// A value that passed the rules: to the own setter and the owner's thread.
  [[gnu::noinline]] ParamResult handOver(T candidate) {
    if (!executor)
      return setter(candidate);
    if (!setter && executor->post) {
      executor->posted.store(true, std::memory_order_relaxed);
      executor->post([field = field, candidate = std::move(candidate)] {
        *field = candidate;
      });
      return {};
    }
    ParamResult result;
    executor->call([&] { result = apply(candidate); });
    return result;
  }
};

/// A param without a field: read, write and the choices are functions of its
/// source.
template <typename T> struct AccessorParam final : ParamState {
  const Executor *executor = nullptr;
  std::function<T()> read;
  std::function<ParamResult(const T &)> write;
  std::function<std::vector<T>()> options;

  ParamRules rules() const override {
    ParamRules result;
    if (options) {
      std::vector<T> list;
      if (executor)
        executor->call([&] { list = options(); });
      else
        list = options();
      for (const auto &option : list)
        result.choices.push_back(ParamAdapter<T>::get(option));
    }
    result.setter = true;
    return result;
  }

  static Value get(const void *object) {
    const auto &self = *static_cast<const AccessorParam *>(object);
    if (!self.executor)
      return ParamAdapter<T>::get(self.read());
    Value result;
    self.executor->call([&] { result = ParamAdapter<T>::get(self.read()); });
    return result;
  }

  static ParamResult set(void *object, const Value &value) {
    auto &self = *static_cast<AccessorParam *>(object);
    T candidate{};
    if (auto converted = detail::convert(candidate, value); !converted)
      return converted;
    if (!self.executor)
      return self.write(candidate);
    ParamResult result;
    self.executor->call([&] { result = self.write(candidate); });
    return result;
  }
};

class Exports {
  std::vector<Export> exports_;
  std::vector<std::string> unitSymbols_;
  std::unordered_map<std::string, uint16_t> unitSymbolIds_;
  std::vector<Param> params_;
  std::deque<Action> actions_;
  std::unordered_map<ExportId, std::unique_ptr<ParamState>> states_;
  /// Params that ask a question: pending until a value is written.
  std::unordered_set<ExportId> awaiting_;
  std::unordered_map<NodeId, std::unique_ptr<Executor>> executors_;

  /// Links of exports marked `linked`: what one follows (target) and who
  /// follows it.
  struct Links {
    ExportLink link;
    size_t valueIndex = std::variant_npos;
    std::vector<ExportId> followers;
    /// A linked action's own call, back when the link ends: its slot calls the
    /// target meanwhile.
    std::function<void(ActionContext &, std::span<const Value>)> own;
    Exports *host = nullptr;
    ExportId self = InvalidExportId;
  };
  std::unordered_map<ExportId, Links> links_;
  std::vector<ExportId> brokenLinks_;
  std::unordered_set<NodeId> aliasOwners_;
  struct WatchedParam {
    ExportId id = InvalidExportId;
    const Revision *revision = nullptr;
    uint64_t seen = 0;
  };
  std::vector<WatchedParam> watched_;

  const Executor *executor(NodeId owner) const {
    const auto it = executors_.find(owner);
    return it == executors_.end() ? nullptr : it->second.get();
  }

  // Names: open addressing over exports and aliases, without a second copy of a
  // name.
  static constexpr uint32_t EmptySlot = std::numeric_limits<uint32_t>::max();
  static constexpr uint32_t RemovedSlot = EmptySlot - 1;
  static constexpr uint32_t AliasEntry = 1u << 31;

  struct Alias {
    std::string name;
    NodeId owner = InvalidNodeId;
    ExportId target = InvalidExportId;
  };
  std::vector<Alias> aliases_;
  std::vector<uint32_t> index_;
  size_t indexUsed_ = 0; // live and removed slots
  size_t indexLive_ = 0;

  static size_t hashKey(NodeId owner, std::string_view name) noexcept {
    return std::hash<std::string_view>{}(name) ^
           (static_cast<size_t>(owner) * 0x9E3779B97F4A7C15ull);
  }

  std::pair<NodeId, std::string_view> keyOf(uint32_t entry) const {
    if (entry & AliasEntry) {
      const auto &alias = aliases_[entry & ~AliasEntry];
      return {alias.owner, alias.name};
    }
    return {exports_[entry].owner, exports_[entry].name};
  }

  uint32_t lookup(NodeId owner, std::string_view name) const {
    if (index_.empty())
      return EmptySlot;
    const size_t mask = index_.size() - 1;
    for (size_t i = hashKey(owner, name) & mask;; i = (i + 1) & mask) {
      const uint32_t entry = index_[i];
      if (entry == EmptySlot)
        return EmptySlot;
      if (entry == RemovedSlot)
        continue;
      const auto [entryOwner, entryName] = keyOf(entry);
      if (entryOwner == owner && entryName == name)
        return entry;
    }
  }

  void place(uint32_t entry) {
    const auto [owner, name] = keyOf(entry);
    const size_t mask = index_.size() - 1;
    size_t i = hashKey(owner, name) & mask;
    while (index_[i] != EmptySlot)
      i = (i + 1) & mask;
    index_[i] = entry;
    ++indexUsed_;
    ++indexLive_;
  }

  void index(uint32_t entry) {
    if ((indexUsed_ + 1) * 4 > index_.size() * 3) {
      size_t size = 16;
      while (size * 3 < (indexLive_ + 1) * 8)
        size *= 2; // live entries at most 3/8 after a rehash
      std::vector<uint32_t> old =
          std::exchange(index_, std::vector<uint32_t>(size, EmptySlot));
      indexUsed_ = indexLive_ = 0;
      for (uint32_t kept : old)
        if (kept != EmptySlot && kept != RemovedSlot)
          place(kept);
    }
    place(entry);
  }

  void claim(NodeId owner, std::string_view name) const {
    if (lookup(owner, name) != EmptySlot)
      throw Exception<Exports>("Export #{}:'{}' already exists", owner, name);
  }

  ExportId record(NodeId owner, std::string_view name, ExportKind kind,
                  size_t slot) {
    const auto id = static_cast<ExportId>(exports_.size());
    exports_.push_back({.name = std::string(name),
                        .owner = owner,
                        .slot = static_cast<uint32_t>(slot),
                        .kind = kind});
    index(id);
    return id;
  }

  [[noreturn, gnu::cold, gnu::noinline]] static void notWritable(ExportId id) {
    throw Exception<Exports>("Export #{} is not writable", id);
  }

  const Param &writable(ExportId id) const {
    if (id >= exports_.size() || exports_[id].owner == InvalidNodeId ||
        exports_[id].kind != ExportKind::Param ||
        !params_[exports_[id].slot].set) [[unlikely]]
      notWritable(id);
    return params_[exports_[id].slot];
  }

  using Observer = std::function<void(ExportId, ParamChange)>;
  struct Observation {
    uint64_t token = 0;
    std::unique_ptr<Observer> callback;
  };
  std::vector<Observation> observers_;
  std::vector<std::unique_ptr<Observer>>
      unobserved_; // dropped while notifying: freed after
  uint32_t notifying_ = 0;
  uint64_t nextObserver_ = 1;
  Mutations *mutations_ = nullptr;
  const void *registry_ = nullptr;
  uint64_t (*generationOf_)(const void *, NodeId) = nullptr;
  bool recording_ = false;

  uint64_t ownerGeneration(NodeId owner) const noexcept {
    return (generationOf_ && registry_ && owner != InvalidNodeId)
               ? generationOf_(registry_, owner)
               : 0;
  }

  Value safeValue(ExportId id) const {
    if (!live(id))
      return {};
    if (exports_[id].alias) [[unlikely]] {
      const auto [t, comp] = resolveAliasTarget(id);
      if (t == InvalidExportId)
        return {};
      Value raw = safeValue(t);
      if (comp >= 0) {
        Value extracted;
        std::string reason;
        return detail::extractComponent(raw, comp, extracted, reason)
                   ? extracted
                   : Value{};
      }
      return raw;
    }
    if (exports_[id].kind != ExportKind::Param)
      return {};
    const Param &param = params_[exports_[id].slot];
    return param.get ? param.get(param.object) : Value{};
  }

  ParamSnapshot captureSnapshot(ExportId id) const {
    ParamSnapshot snap;
    snap.value = safeValue(id);
    if (const ExportLink *linked = link(id))
      snap.link = linked->name;
    snap.rangeOverride = rangeOverride(id);
    return snap;
  }

  void notify(ExportId id, ParamChange change) {
    if (observers_.empty())
      return;
    ++notifying_;
    struct Done {
      Exports &self;
      ~Done() {
        if (--self.notifying_ != 0 || self.unobserved_.empty())
          return;
        self.unobserved_.clear();
        std::erase_if(self.observers_,
                      [](const Observation &entry) { return !entry.callback; });
      }
    } done{*this};
    // Observers added meanwhile wait for the next change.
    const size_t count = observers_.size();
    for (size_t i = 0; i < count; ++i)
      if (const Observer *callback = observers_[i].callback.get())
        (*callback)(id, change);
  }

public:
  // Observe explicit parameter edits; direct C++ field writes and resolved raw
  // setters (e.g. transient input routing) do not emit these events.
  uint64_t observeParameters(Observer callback) {
    const auto token = nextObserver_++;
    observers_.push_back(
        {token, std::make_unique<Observer>(std::move(callback))});
    return token;
  }

  void unobserveParameters(uint64_t token) {
    const auto it = std::ranges::find(observers_, token, &Observation::token);
    if (it == observers_.end())
      return;
    if (notifying_ == 0) {
      observers_.erase(it);
      return;
    }
    unobserved_.push_back(std::move(it->callback));
  }

  void reset(ExportId id) {
    writable(id);
    notify(id, ParamChange::Reset);
  }

  void bindMutations(Mutations *mutations, const void *registry,
                     uint64_t (*generationOf)(const void *, NodeId)) noexcept {
    mutations_ = mutations;
    registry_ = registry;
    generationOf_ = generationOf;
    if (mutations_)
      mutations_->bindRecordingFlag(&recording_);
  }

  /// Read, write and call every export of `owner` on the thread that owns the
  /// object's state: `call` runs work there and waits, `post` (optional) hands
  /// work over. A plain write is posted, so it costs no wait; reads, calls and
  /// own setters wait their turn after it, so observers and a later save see
  /// the new value. Declare it before the object's exports.
  void executeOn(NodeId owner,
                 std::function<void(const std::function<void()> &)> call,
                 std::function<void(std::function<void()>)> post = {}) {
    for (const auto &entry : exports_)
      if (entry.owner == owner && !entry.accessor)
        throw Exception<Exports>(
            "executeOn for node #{} must precede its exports ('{}')", owner,
            entry.name);
    auto run = std::make_unique<Executor>();
    run->call = std::move(call);
    run->post = std::move(post);
    executors_.insert_or_assign(owner, std::move(run));
  }

  /// Wait until the writes posted to the owner's thread have run: before the
  /// object goes.
  void settle(NodeId owner) {
    const auto it = executors_.find(owner);
    if (it == executors_.end() || !it->second->posted.exchange(false))
      return;
    it->second->call([] {});
  }

  template <typename T>
  ExportId param(NodeId owner, std::string_view name, T &value) {
    claim(owner, name);
    const size_t slot = params_.size();
    std::unique_ptr<TypedParam<T>> state;
    if (const Executor *run = executor(owner)) {
      state = std::make_unique<TypedParam<T>>();
      state->field = &value;
      state->executor = run;
      params_.push_back(
          {state.get(), &TypedParam<T>::get, &TypedParam<T>::set});
    } else {
      params_.push_back(
          {&value, &detail::PlainParam<T>::get, &detail::PlainParam<T>::set});
    }
    const ExportId id = record(owner, name, ExportKind::Param, slot);
    if (state)
      states_.emplace(id, std::move(state));
    return id;
  }

  /// A param over functions of its source. By default it ignores executeOn
  /// (kernel choices decide on their own); pass `useExecutor = true` to run
  /// reads/writes on the owner's queue.
  template <typename T>
  ExportId accessor(NodeId owner, std::string_view name,
                    std::function<T()> read,
                    std::function<ParamResult(const T &)> write,
                    std::function<std::vector<T>()> options = {},
                    bool useExecutor = false) {
    claim(owner, name);
    auto state = std::make_unique<AccessorParam<T>>();
    if (useExecutor)
      state->executor = executor(owner);
    state->read = std::move(read);
    state->write = std::move(write);
    state->options = std::move(options);
    const size_t slot = params_.size();
    params_.push_back(
        {state.get(), &AccessorParam<T>::get, &AccessorParam<T>::set});
    const ExportId id = record(owner, name, ExportKind::Param, slot);
    exports_[id].accessor = true;
    states_.emplace(id, std::move(state));
    return id;
  }

  /// The typed state of a param, made on first use: for its rules and setter
  /// (composition).
  template <typename T> TypedParam<T> &typedParam(ExportId id) {
    writable(id);
    if (exports_[id].accessor)
      throw Exception<Exports>(
          "Rules like range/choices/maxLength are not supported on accessor "
          "param '{}'",
          exports_[id].name);
    if (const auto it = states_.find(id); it != states_.end())
      return static_cast<TypedParam<T> &>(*it->second);
    Param &param = params_[exports_[id].slot];
    auto state = std::make_unique<TypedParam<T>>();
    state->field = static_cast<T *>(param.object);
    param = {state.get(), &TypedParam<T>::get, &TypedParam<T>::set};
    auto &typed = *state;
    states_.emplace(id, std::move(state));
    return typed;
  }

  /// A param asks a question: pending choices list it until a value is written.
  void await(ExportId id) {
    writable(id);
    awaiting_.insert(id);
    exports_[id].awaiting = true;
  }

  /// Params still waiting for an answer.
  std::vector<ExportId> awaiting() const {
    return {awaiting_.begin(), awaiting_.end()};
  }

  /// Rules of a param for tools; empty when it has none.
  ParamRules rules(ExportId id) const {
    if (id < exports_.size() && exports_[id].alias) [[unlikely]] {
      const ExportId t = resolveAlias(id);
      return t != InvalidExportId ? rules(t) : ParamRules{};
    }
    const auto it = states_.find(id);
    ParamRules result =
        it == states_.end() ? ParamRules{} : it->second->rules();
    result.locked = locked(id);
    result.unit = unit(id);
    return result;
  }

  /// Intern a unit symbol string into a compact 1-based uint16_t id (0 =
  /// unitless/empty).
  uint16_t internUnit(std::string_view symbol) {
    if (symbol.empty())
      return 0u;
    const std::string key(symbol);
    if (const auto it = unitSymbolIds_.find(key); it != unitSymbolIds_.end())
      return it->second;
    if (unitSymbols_.size() >= std::numeric_limits<uint16_t>::max())
      throw Exception<Exports>("Too many interned unit symbols");
    const uint16_t id = static_cast<uint16_t>(unitSymbols_.size() + 1);
    unitSymbols_.push_back(key);
    unitSymbolIds_.emplace(unitSymbols_.back(), id);
    return id;
  }

  /// Interned unit symbol for a unit id, or empty view if unitless/unknown.
  std::string_view unitSymbol(uint16_t unitId) const noexcept {
    if (unitId == 0u || unitId > unitSymbols_.size())
      return {};
    return unitSymbols_[unitId - 1];
  }

  uint16_t unitCount() const noexcept {
    return static_cast<uint16_t>(unitSymbols_.size());
  }

  /// Opaque unit id attached to an export (0 = unitless).
  uint16_t unit(ExportId id) const noexcept {
    if (!live(id))
      return uint16_t{0};
    if (exports_[id].alias) [[unlikely]] {
      const ExportId t = resolveAlias(id);
      return t != InvalidExportId ? unit(t) : uint16_t{0};
    }
    return exports_[id].unit;
  }

  /// Attach an opaque unit id to an export during composition.
  void setUnit(ExportId id, uint16_t unitId) {
    if (live(id))
      exports_[id].unit = unitId;
  }

  /// Intern and attach a unit symbol to an export during composition.
  void setUnit(ExportId id, std::string_view symbol) {
    if (live(id))
      exports_[id].unit = internUnit(symbol);
  }

  /// Whether an export (param or action) is marked locked as a soft guard.
  bool locked(ExportId id) const noexcept {
    if (!live(id))
      return false;
    if (exports_[id].alias) [[unlikely]] {
      const ExportId t = resolveAlias(id);
      return t != InvalidExportId && locked(t);
    }
    return exports_[id].locked;
  }

  /// Set initial locked state during composition (without notifying observers).
  void lock(ExportId id, bool value = true) {
    if (live(id))
      exports_[id].locked = value;
  }

  /// Toggle locked state of an export at runtime and notify observers.
  ParamResult setLocked(ExportId id, bool value) {
    if (!live(id))
      return reject(ParamError::Invalid, std::format("no export #{}", id));
    if (exports_[id].alias) [[unlikely]] {
      const ExportId t = resolveAlias(id);
      return t == InvalidExportId ? refuseLink("broken alias")
                                  : setLocked(t, value);
    }
    if (exports_[id].locked == value)
      return {};
    exports_[id].locked = value;
    notify(id, ParamChange::Lock);
    return {};
  }

  std::optional<ParamRange> rangeOverride(ExportId id) const {
    if (id < exports_.size() && exports_[id].alias) [[unlikely]] {
      const ExportId t = resolveAlias(id);
      return t != InvalidExportId ? rangeOverride(t) : std::nullopt;
    }
    const auto it = states_.find(id);
    return it == states_.end() ? std::nullopt : it->second->rangeOverride();
  }

  ParamResult changeRange(ExportId id, const std::optional<ParamRange> &range,
                          const std::optional<Value> &value = {}) {
    if (!live(id))
      return reject(ParamError::Type,
                    "range requires an active numeric parameter");
    if (exports_[id].alias) [[unlikely]] {
      const ExportId t = resolveAlias(id);
      return t == InvalidExportId ? refuseLink("broken alias")
                                  : changeRange(t, range, value);
    }
    if (exports_[id].kind != ExportKind::Param)
      return reject(ParamError::Type,
                    "range requires an active numeric parameter");
    const bool record = recording_;
    NodeId owner = InvalidNodeId;
    uint64_t ownerGen = 0;
    std::string exportName;
    ParamSnapshot before;
    if (record) {
      owner = exports_[id].owner;
      ownerGen = ownerGeneration(owner);
      exportName = exports_[id].name;
      before = captureSnapshot(id);
    }
    if (auto result = replaceRange(id, range, value); !result)
      return result;
    notify(id, ParamChange::Range);
    if (value && live(id))
      (void)written(id, *value);
    if (record && mutations_ && mutations_->recording()) {
      ParamSnapshot after =
          live(id) ? captureSnapshot(id)
                   : ParamSnapshot{value.value_or(before.value), {}, {}};
      const bool linkChanged = before.link != after.link;
      mutations_->emit(ParamMutation{id, owner, ownerGen, std::move(exportName),
                                     std::move(before), std::move(after), true,
                                     linkChanged});
    }
    return {};
  }

  template <typename... Args, typename F>
  ExportId action(NodeId owner, std::string_view name, F &&callback,
                  ArgumentNames<sizeof...(Args)> names = {}) {
    static_assert(optionalArgumentsAreTrailing<Args...>(),
                  "Optional action arguments must follow required arguments");

    claim(owner, name);
    const size_t slot = actions_.size();

    using Callback = std::decay_t<F>;
    auto inner = [callback = Callback(std::forward<F>(callback))](
                     ActionContext &context,
                     std::span<const Value> arguments) mutable {
      constexpr size_t required = requiredArgumentCount<Args...>();
      if (arguments.size() < required || arguments.size() > sizeof...(Args)) {
        if constexpr (required == sizeof...(Args)) {
          throw Exception<Action>("Expected {} arguments, received {}",
                                  required, arguments.size());
        } else {
          throw Exception<Action>("Expected {} to {} arguments, received {}",
                                  required, sizeof...(Args), arguments.size());
        }
      }

      invokeCallback<Args...>(callback, context, arguments,
                              std::index_sequence_for<Args...>{});
    };
    const Executor *run = executor(owner);
    actions_.push_back(
        {.invoke =
             [this, run, inner = std::move(inner)](
                 ActionContext &context,
                 std::span<const Value> arguments) mutable {
               if (run)
                 run->call([&] { inner(context, arguments); });
               else
                 inner(context, arguments);
               if (mutations_ && mutations_->recording()) {
                 for (auto &event : context.takeMutations())
                   mutations_->emit(event);
               } else {
                 (void)context.takeMutations();
               }
             },
         .argumentTypes = {argumentType<Args>()...},
         .argumentNames = {names.names.begin(), names.names.end()},
         .requiredArguments = requiredArgumentCount<Args...>()});

    return record(owner, name, ExportKind::Action, slot);
  }

  /// Live exports owned by a node, in registration order (aliases excluded).
  std::vector<ExportId> owned(NodeId owner) const {
    std::vector<ExportId> result;
    for (ExportId id = 0; id < exports_.size(); ++id)
      if (exports_[id].owner == owner)
        result.push_back(id);
    return result;
  }

  ExportId find(NodeId owner, std::string_view name) const {
    const uint32_t entry = lookup(owner, name);
    if (entry == EmptySlot)
      return InvalidExportId;
    return entry & AliasEntry ? aliases_[entry & ~AliasEntry].target : entry;
  }

  void alias(NodeId owner, std::string_view name, ExportId target) {
    if (target >= exports_.size() || exports_[target].owner != owner)
      throw Exception<Exports>("Export #{} does not belong to node #{}", target,
                               owner);
    claim(owner, name);
    aliases_.push_back({std::string(name), owner, target});
    index(static_cast<uint32_t>(aliases_.size() - 1) | AliasEntry);
  }

  /// Ids are given in order and never reused: an id at or above an earlier size
  /// is newer.
  ExportId size() const noexcept {
    return static_cast<ExportId>(exports_.size());
  }

  const Export *get(ExportId id) const {
    return id < exports_.size() ? &exports_[id] : nullptr;
  }

  void allowAliases(NodeId owner) { aliasOwners_.insert(owner); }
  bool allowsAliases(NodeId owner) const noexcept {
    return aliasOwners_.contains(owner);
  }
  bool isAlias(ExportId id) const noexcept {
    return live(id) && exports_[id].alias;
  }

  std::pair<ExportId, int8_t> resolveAliasTarget(ExportId id) const noexcept {
    int8_t component = -1;
    for (size_t hops = 0;
         id < exports_.size() && exports_[id].alias && hops < 32; ++hops) {
      const auto it = links_.find(id);
      if (it == links_.end() || it->second.link.target == InvalidExportId)
        return {InvalidExportId, -1};
      if (component < 0 && it->second.link.component >= 0)
        component = it->second.link.component;
      id = it->second.link.target;
    }
    if (!live(id) || exports_[id].alias)
      return {InvalidExportId, -1};
    return {id, component};
  }

  ExportId resolveAlias(ExportId id) const noexcept {
    return resolveAliasTarget(id).first;
  }

  /// Create or retarget a dynamic proxy export on a node that declared
  /// `allowAliases(owner)`. Owns no slot in `params_`/`actions_`.
  ParamResult addAlias(NodeId owner, std::string_view name, ExportId target,
                       std::string_view targetName,
                       std::span<const Value> boundArgs = {},
                       int8_t component = -1) {
    if (!allowsAliases(owner))
      return refuseLink(
          std::format("node #{} does not allow dynamic aliases", owner));
    ExportId existing = find(owner, name);
    if (existing != InvalidExportId && !exports_[existing].alias)
      return refuseLink(
          std::format("'{}' is already a non-alias export", name));

    const bool targetLive = target != InvalidExportId && live(target);
    ExportKind targetKind = ExportKind::Param;
    if (targetLive) {
      if (existing != InvalidExportId) {
        for (ExportId at = target; at != InvalidExportId; at = targetOf(at))
          if (at == existing)
            return refuseLink(std::format("'{}' would follow itself", name));
      }
      const ExportId resolved =
          exports_[target].alias ? resolveAlias(target) : target;
      targetKind = resolved != InvalidExportId ? exports_[resolved].kind
                                               : exports_[target].kind;
      if (component >= 0 && targetKind != ExportKind::Param)
        return refuseLink("component alias requires a parameter");
    }

    ExportId id = existing;
    if (id != InvalidExportId) {
      detach(id);
    } else {
      claim(owner, name);
      id = record(owner, name, ExportKind::Param, 0);
      exports_[id].alias = true;
    }
    exports_[id].linked = true;
    std::vector<Value> bound(boundArgs.begin(), boundArgs.end());
    if (!targetLive) {
      links_[id].own = {};
      links_[id].link = {InvalidExportId, std::string(targetName), component,
                         std::move(bound)};
      if (std::ranges::find(brokenLinks_, id) == brokenLinks_.end())
        brokenLinks_.push_back(id);
      return refuseLink(std::format("no export '{}'", targetName));
    }
    exports_[id].kind = targetKind;
    auto &entryLinks = links_[id];
    entryLinks.link = {target,
                       std::string(targetName.empty()
                                       ? std::string_view{exports_[target].name}
                                       : targetName),
                       component, std::move(bound)};
    if (targetKind == ExportKind::Action)
      entryLinks.own = [this, id](ActionContext &context,
                                  std::span<const Value> arguments) {
        invoke(id, context, arguments);
      };
    else
      entryLinks.own = {};
    links_[target].followers.push_back(id);
    exports_[target].linked = true;
    std::erase(brokenLinks_, id);
    if (exports_[id].kind == ExportKind::Param)
      notify(id, ParamChange::Link);
    return {};
  }

  void removeAlias(ExportId id) {
    if (isAlias(id))
      drop(id);
  }

  Value value(ExportId id) const {
    if (id < exports_.size() && exports_[id].alias) [[unlikely]] {
      const auto [t, comp] = resolveAliasTarget(id);
      if (t == InvalidExportId)
        throw Exception<Exports>("Alias #{} target is missing", id);
      Value raw = value(t);
      if (comp >= 0) {
        Value extracted;
        std::string reason;
        if (!detail::extractComponent(raw, comp, extracted, reason))
          throw Exception<Exports>("Alias #{}: {}", id, reason);
        return extracted;
      }
      return raw;
    }
    if (id >= exports_.size() || exports_[id].kind != ExportKind::Param ||
        !params_[exports_[id].slot].get)
      throw Exception<Exports>("Export #{} is not readable", id);
    const Param &param = params_[exports_[id].slot];
    return param.get(param.object);
  }

  template <typename T> T value(ExportId id) const {
    return value(id).get<T>();
  }

  /// Write a param: type, rules, setter, then observers — only when it is
  /// accepted.
  [[gnu::no_stack_protector]] LATTICE_ALWAYS_INLINE ParamResult
  set(ExportId id, const Value &value) {
    if (id < exports_.size() && exports_[id].alias) [[unlikely]]
      return setAlias(id, value);
    const Param &param = writable(id);
    if (recording_) [[unlikely]]
      return setRecorded(id, value);
    const bool special = exports_[id].linked | exports_[id].awaiting;
    ParamResult result = param.set(param.object, value);
    if (!result)
      return result;
    if (!live(id)) [[unlikely]]
      return result;
    if (special) [[unlikely]]
      return written(id, value);
    notify(id, ParamChange::Set);
    return result;
  }

  template <typename T> ParamResult set(ExportId id, T value) {
    return set(id, Value{std::move(value)});
  }

  /// Apply an ephemeral value override (e.g. CLI --set): validates, detaches
  /// any existing link, pushes to followers, and notifies ParamChange::Override
  /// without emitting Set or ParamMutation.
  [[gnu::cold]] ParamResult overrideValue(ExportId id, const Value &value) {
    if (id < exports_.size() && exports_[id].alias) [[unlikely]] {
      const auto [t, comp] = resolveAliasTarget(id);
      if (t == InvalidExportId)
        return refuseLink("broken alias");
      if (comp >= 0) {
        Value updated;
        if (auto res =
                detail::replaceComponent(safeValue(t), comp, value, updated);
            !res)
          return res;
        return overrideValue(t, updated);
      }
      return overrideValue(t, value);
    }
    const Param &param = writable(id);
    ParamResult result = param.set(param.object, value);
    if (!result || !live(id))
      return result;
    if (exports_[id].linked)
      detach(id);
    answered(id);
    notify(id, ParamChange::Override);
    if (live(id) && exports_[id].linked)
      push(id, value);
    return result;
  }

  void invoke(ExportId id, ActionContext &context,
              std::span<const Value> arguments = {}) {
    if (id < exports_.size() && exports_[id].alias) [[unlikely]] {
      std::vector<ExportId> chain;
      ExportId cur = id;
      for (size_t hops = 0;
           cur < exports_.size() && exports_[cur].alias && hops < 32; ++hops) {
        const auto it = links_.find(cur);
        if (it == links_.end() || it->second.link.target == InvalidExportId)
          throw Exception<Exports>("Alias #{} target is missing", id);
        chain.push_back(cur);
        cur = it->second.link.target;
      }
      if (!live(cur) || exports_[cur].alias)
        throw Exception<Exports>("Alias #{} target is missing", id);
      std::vector<Value> merged;
      for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (const auto lit = links_.find(*it); lit != links_.end()) {
          const auto &bound = lit->second.link.boundArgs;
          merged.insert(merged.end(), bound.begin(), bound.end());
        }
      }
      if (!merged.empty()) {
        merged.insert(merged.end(), arguments.begin(), arguments.end());
        invoke(cur, context, merged);
        return;
      }
      invoke(cur, context, arguments);
      return;
    }
    if (id >= exports_.size() || exports_[id].kind != ExportKind::Action ||
        !actions_[exports_[id].slot].invoke)
      throw Exception<Exports>("Export #{} is not callable", id);

    // Copy before invoking: an action may add new nodes/actions and reallocate
    // `actions_`.
    auto callback = actions_[exports_[id].slot].invoke;
    callback(context, arguments);
  }

  /// Convert `source` (optionally extracting `.x/.y/.z/.w` `component`) into
  /// `destSample`'s value type when compatible; returns nullopt otherwise.
  static std::optional<Value> coerceLinkValue(const Value &source,
                                              int8_t component,
                                              const Value &destSample) {
    Value out;
    std::string reason;
    if (!detail::coerceLinkValue(source, component, destSample.index(), out,
                                 reason))
      return std::nullopt;
    return out;
  }

  /// Watch a header-only Revision counter for a read-only/derived param updated
  /// from another thread; maintain() drains changes automatically.
  void watch(ExportId id, const Revision &revision) {
    if (!live(id) || exports_[id].kind != ExportKind::Param)
      throw Exception<Exports>("Cannot watch non-parameter export #{}", id);
    const uint64_t initial = revision.read();
    for (auto &entry : watched_) {
      if (entry.id == id) {
        entry.revision = &revision;
        entry.seen = initial;
        return;
      }
    }
    watched_.push_back({id, &revision, initial});
  }

  /// Notify observers and followers of a derived/read-only param whose backing
  /// state changed.
  void notifyDerived(ExportId id) {
    if (!live(id) || exports_[id].kind != ExportKind::Param)
      return;
    const bool linked = exports_[id].linked;
    if (!linked && observers_.empty())
      return;
    const Value current = value(id);
    notify(id, ParamChange::Follow);
    if (linked && live(id))
      push(id, current);
  }

  /// Drain watched Revisions on the host thread, notifying observers and
  /// pushing updated values to any followers. Fast no-op when nothing changed.
  void flushChanged() {
    if (watched_.empty()) [[likely]]
      return;
    std::vector<ExportId> batch;
    for (auto &entry : watched_) {
      const uint64_t current = entry.revision->read();
      if (current != entry.seen) {
        entry.seen = current;
        if (std::ranges::find(batch, entry.id) == batch.end())
          batch.push_back(entry.id);
      }
    }
    for (const ExportId id : batch)
      notifyDerived(id);
  }

  bool hasBrokenLinks() const noexcept { return !brokenLinks_.empty(); }
  std::span<const ExportId> brokenLinks() const noexcept {
    return brokenLinks_;
  }

  /// Point `from` at `to` of the same kind: a param takes its value from now
  /// on, an action forwards calls to it. A write of its own (set) ends a
  /// param's link; the name is what tools show (`&bg`), the target's by
  /// default.
  ParamResult link(ExportId from, ExportId to, std::string_view name = {},
                   int8_t component = -1) {
    return connect(from, to, name, true, nullptr, component);
  }

  ParamResult linkRange(ExportId from, ExportId to, std::string_view name,
                        const std::optional<ParamRange> &range,
                        int8_t component = -1) {
    return connect(from, to, name, true, &range, component);
  }

  /// A link the declaration brings (composition or ephemeral startup override):
  /// no observer hears it, it is not an edit.
  ParamResult follow(ExportId from, ExportId to, std::string_view name = {},
                     int8_t component = -1) {
    return connect(from, to, name, false, nullptr, component);
  }

  /// Reconnect a previously valid broken link once its target exists again:
  /// updates followers and observers with `ParamChange::Follow`.
  ParamResult reconnect(ExportId from, ExportId to, std::string_view name = {},
                        int8_t component = -1) {
    if (live(from) && exports_[from].alias)
      return reconnectAlias(from, to, name, component);
    ParamResult result = connect(from, to, name, false, nullptr, component);
    if (result && live(from) && exports_[from].kind == ExportKind::Param)
      notify(from, ParamChange::Follow);
    return result;
  }

  /// End the link of `id`, keeping the value it has: Set to observers, the
  /// value is its own now.
  void unlink(ExportId id) {
    if (id >= exports_.size() || !exports_[id].linked || exports_[id].alias)
      return;
    const bool record = recording_ && exports_[id].kind == ExportKind::Param &&
                        link(id) != nullptr;
    NodeId owner = InvalidNodeId;
    uint64_t ownerGen = 0;
    std::string exportName;
    ParamSnapshot before;
    if (record) {
      owner = exports_[id].owner;
      ownerGen = ownerGeneration(owner);
      exportName = exports_[id].name;
      before = captureSnapshot(id);
    }
    if (!detach(id))
      return;
    if (exports_[id].kind == ExportKind::Param) {
      notify(id, ParamChange::Set);
      if (record && mutations_ && mutations_->recording()) {
        ParamSnapshot after{live(id) ? safeValue(id) : before.value,
                            std::nullopt, std::nullopt};
        mutations_->emit(ParamMutation{id, owner, ownerGen,
                                       std::move(exportName), std::move(before),
                                       std::move(after), false, true});
      }
    }
  }

  /// The link of an export, or nullptr.
  const ExportLink *link(ExportId id) const {
    if (id >= exports_.size() || !exports_[id].linked)
      return nullptr;
    const auto it = links_.find(id);
    return it == links_.end() || it->second.link.name.empty()
               ? nullptr
               : &it->second.link;
  }

  void invoke(ExportId id) {
    ActionContext context;
    invoke(id, context);
  }

  ResolvedExport resolve(ExportId id) {
    const auto &entry = exports_.at(id);
    if (entry.alias) [[unlikely]] {
      const auto [t, comp] = resolveAliasTarget(id);
      if (t == InvalidExportId)
        return {};
      if (exports_[t].kind == ExportKind::Param && comp >= 0) {
        auto &linkState = links_[id];
        linkState.host = this;
        linkState.self = id;
        return {.id = id,
                .object = &linkState,
                .get = [](const void *object) -> Value {
                  const auto *l = static_cast<const Links *>(object);
                  return l->host->value(l->self);
                },
                .set = [](void *object, const Value &v) -> ParamResult {
                  auto *l = static_cast<Links *>(object);
                  return l->host->set(l->self, v);
                }};
      }
      auto resolved = resolve(t);
      resolved.id = id;
      if (exports_[t].kind == ExportKind::Action) {
        size_t boundCount = 0;
        for (ExportId cur = id; cur < exports_.size() && exports_[cur].alias;) {
          const auto lit = links_.find(cur);
          if (lit == links_.end())
            break;
          boundCount += lit->second.link.boundArgs.size();
          cur = lit->second.link.target;
        }
        if (boundCount > 0) {
          auto &linkState = links_[id];
          if (!linkState.own)
            linkState.own = [this, id](ActionContext &context,
                                       std::span<const Value> arguments) {
              invoke(id, context, arguments);
            };
          resolved.object = &linkState;
          resolved.invoke = [](void *object, ActionContext &context,
                               std::span<const Value> arguments) {
            auto callback = static_cast<Links *>(object)->own;
            if (callback)
              callback(context, arguments);
          };
          const size_t trimmed =
              std::min(boundCount, resolved.argumentTypes.size());
          resolved.argumentTypes = resolved.argumentTypes.subspan(trimmed);
          const size_t trimmedNames =
              std::min(boundCount, resolved.argumentNames.size());
          resolved.argumentNames = resolved.argumentNames.subspan(trimmedNames);
          resolved.requiredArguments =
              resolved.requiredArguments > boundCount
                  ? resolved.requiredArguments - boundCount
                  : 0;
        }
      }
      return resolved;
    }

    if (entry.kind == ExportKind::Param) {
      const auto &param = params_[entry.slot];
      return {
          .id = id, .object = param.object, .get = param.get, .set = param.set};
    }

    // A linked action resolves to where its calls go now.
    auto &action = actions_[entry.slot];

    return {.id = id,
            .object = &action,
            .invoke =
                [](void *object, ActionContext &context,
                   std::span<const Value> arguments) {
                  auto callback = static_cast<Action *>(object)->invoke;
                  if (callback)
                    callback(context, arguments);
                },
            .argumentTypes = action.argumentTypes,
            .argumentNames = action.argumentNames,
            .requiredArguments = action.requiredArguments};
  }

  /// Remove one export (a param the kernel made and no longer needs).
  void drop(ExportId id) {
    if (id >= exports_.size() || exports_[id].owner == InvalidNodeId)
      return;
    for (auto &entry : index_)
      if (entry == id) {
        entry = RemovedSlot;
        --indexLive_;
      }
    std::erase_if(watched_,
                  [id](const WatchedParam &entry) { return entry.id == id; });
    const bool parameter = exports_[id].kind == ExportKind::Param;
    const bool isAliasExport = exports_[id].alias;
    if (exports_[id].linked)
      forget(id);
    exports_[id].owner = InvalidNodeId;
    if (!isAliasExport) {
      if (parameter)
        params_[exports_[id].slot] = {};
      else
        actions_[exports_[id].slot] = {};
    }
    states_.erase(id);
    awaiting_.erase(id);
    if (parameter)
      notify(id, ParamChange::Remove);
  }

  void remove(NodeId owner) {
    settle(owner);
    aliasOwners_.erase(owner);
    if (!index_.empty())
      for (auto &entry : index_)
        if (entry != EmptySlot && entry != RemovedSlot &&
            keyOf(entry).first == owner) {
          entry = RemovedSlot;
          --indexLive_;
        }
    std::erase_if(watched_, [this, owner](const WatchedParam &entry) {
      return entry.id < exports_.size() && exports_[entry.id].owner == owner;
    });
    // Exports go first (below); the executor is not used by anything after
    // that.
    struct DropExecutor {
      std::unordered_map<NodeId, std::unique_ptr<Executor>> &executors;
      NodeId owner;
      ~DropExecutor() { executors.erase(owner); }
    } dropExecutor{executors_, owner};

    for (ExportId id = 0; id < exports_.size(); ++id) {
      if (exports_[id].owner != owner)
        continue;

      const bool parameter = exports_[id].kind == ExportKind::Param;
      const bool isAliasExport = exports_[id].alias;
      awaiting_.erase(id);
      if (exports_[id].linked)
        forget(id);
      exports_[id].owner = InvalidNodeId;
      if (!isAliasExport) {
        if (parameter)
          params_[exports_[id].slot] = {};
        else
          actions_[exports_[id].slot] = {};
      }
      states_.erase(id);
      if (parameter)
        notify(id, ParamChange::Remove);
    }
    for (auto &alias : aliases_)
      if (alias.owner == owner)
        alias = {};
  }

private:
  [[gnu::cold]] static ParamResult refuseLink(std::string message) {
    return reject(ParamError::Link, std::move(message));
  }

  void answered(ExportId id) {
    if (!std::exchange(exports_[id].awaiting, false))
      return;
    awaiting_.erase(id);
  }

  bool live(ExportId id) const {
    return id < exports_.size() && exports_[id].owner != InvalidNodeId;
  }

  ExportId targetOf(ExportId id) const {
    if (!exports_[id].linked)
      return InvalidExportId;
    const auto it = links_.find(id);
    return it == links_.end() ? InvalidExportId : it->second.link.target;
  }

  /// A linked action's own call is back in its slot (link ended or broke).
  void restore(ExportId id, Links &links) {
    if (links.own && !exports_[id].alias)
      actions_[exports_[id].slot].invoke = std::move(links.own);
    links.own = {};
  }

  /// `id` is neither linked nor followed any more: its flag goes.
  void tidy(ExportId id) {
    const auto it = links_.find(id);
    if (it != links_.end() && it->second.link.name.empty() &&
        it->second.followers.empty())
      links_.erase(it);
    if (!links_.contains(id))
      exports_[id].linked = false;
  }

  /// End what `id` follows, keeping its value; false when it followed nothing.
  bool detach(ExportId id) {
    if (!brokenLinks_.empty())
      std::erase(brokenLinks_, id);
    if (id >= exports_.size() || !exports_[id].linked)
      return false;
    const auto it = links_.find(id);
    if (it == links_.end() || it->second.link.name.empty())
      return false;
    it->second.valueIndex = std::variant_npos;
    const ExportId target = std::exchange(it->second.link, {}).target;
    restore(id, it->second);
    if (target != InvalidExportId)
      if (const auto followed = links_.find(target); followed != links_.end()) {
        std::erase(followed->second.followers, id);
        tidy(target);
      }
    tidy(id);
    return true;
  }

  [[gnu::cold, gnu::noinline]] ParamResult setAlias(ExportId id,
                                                    const Value &value) {
    const auto [t, comp] = resolveAliasTarget(id);
    if (t == InvalidExportId)
      return refuseLink("broken alias");
    if (comp >= 0) {
      Value updated;
      if (auto res =
              detail::replaceComponent(safeValue(t), comp, value, updated);
          !res)
        return res;
      return set(t, updated);
    }
    return set(t, value);
  }

  /// A write of its own to a param that waited for an answer, is linked or
  /// followed: the question is answered, its link ends, the followers take the
  /// value.
  [[gnu::cold, gnu::noinline]] ParamResult written(ExportId id,
                                                   const Value &value) {
    detach(id);
    answered(id);
    notify(id, ParamChange::Set);
    push(id, value);
    return {};
  }

  [[gnu::cold, gnu::noinline]] ParamResult setRecorded(ExportId id,
                                                       const Value &value) {
    const NodeId owner = exports_[id].owner;
    const uint64_t ownerGen = ownerGeneration(owner);
    const std::string exportName = exports_[id].name;
    ParamSnapshot before = captureSnapshot(id);
    const Param &param = params_[exports_[id].slot];
    ParamResult result = param.set(param.object, value);
    if (!result)
      return result;
    const bool linked = exports_[id].linked;
    const bool awaiting = exports_[id].awaiting;
    if (linked | awaiting) {
      detach(id);
      answered(id);
    }
    notify(id, ParamChange::Set);
    if (linked)
      push(id, value);
    if (mutations_ && mutations_->recording()) {
      ParamSnapshot after{live(id) ? safeValue(id) : value, std::nullopt,
                          std::nullopt};
      mutations_->emit(ParamMutation{id, owner, ownerGen, exportName,
                                     std::move(before), std::move(after), false,
                                     before.link.has_value()});
    }
    return result;
  }

  /// The followers of `id` (and theirs) take its new value through their own
  /// rules and owner thread.
  void push(ExportId id, const Value &value) {
    if (!exports_[id].linked)
      return;
    const auto it = links_.find(id);
    if (it == links_.end())
      return;
    const auto followers =
        it->second.followers; // an observer may relink meanwhile
    for (const ExportId follower : followers) {
      if (!live(follower))
        continue;
      if (exports_[follower].alias) [[unlikely]] {
        const Value *aliasVal = &value;
        Value extracted;
        if (const auto fit = links_.find(follower);
            fit != links_.end() && fit->second.link.component >= 0) {
          std::string reason;
          if (!detail::extractComponent(value, fit->second.link.component,
                                        extracted, reason))
            continue;
          aliasVal = &extracted;
        }
        notify(follower, ParamChange::Follow);
        push(follower, *aliasVal);
        continue;
      }
      const auto fit = links_.find(follower);
      if (fit == links_.end())
        continue;
      const int8_t comp = fit->second.link.component;
      const size_t destIndex = fit->second.valueIndex;
      Value converted;
      const Value *applied = &value;
      if (comp >= 0 || value.index() != destIndex) {
        std::string reason;
        if (!detail::coerceLinkValue(value, comp, destIndex, converted,
                                     reason)) {
          Message::warning(
              "Exports", "'{}' does not take the value of '{}' it follows: {}",
              exports_[follower].name, exports_[id].name, reason);
          continue;
        }
        applied = &converted;
      }
      const Param &param = params_[exports_[follower].slot];
      if (const auto result = param.set(param.object, *applied); !result) {
        Message::warning("Exports",
                         "'{}' does not take the value of '{}' it follows: {}",
                         exports_[follower].name, exports_[id].name,
                         result.rejection().message);
        continue;
      }
      answered(follower);
      notify(follower, ParamChange::Follow);
      push(follower, *applied);
    }
  }

  [[gnu::cold]] static bool sameArguments(const Action &a, const Action &b) {
    if (a.requiredArguments != b.requiredArguments ||
        a.argumentTypes.size() != b.argumentTypes.size())
      return false;
    for (size_t i = 0; i < a.argumentTypes.size(); ++i)
      if (a.argumentTypes[i].index() != b.argumentTypes[i].index())
        return false;
    return true;
  }

  ParamResult replaceRange(ExportId id, const std::optional<ParamRange> &range,
                           const std::optional<Value> &value) {
    const auto it = states_.find(id);
    if (it == states_.end())
      return reject(ParamError::Range, "parameter has no declared range");
    return it->second->changeRange(range, value);
  }

  ParamResult reconnectAlias(ExportId from, ExportId to, std::string_view name,
                             int8_t component) {
    if (!live(to))
      return refuseLink(std::format("no export #{}", to));
    for (ExportId at = to; at != InvalidExportId; at = targetOf(at))
      if (at == from)
        return refuseLink(
            std::format("'{}' would follow itself", exports_[from].name));
    const ExportId resolved = exports_[to].alias ? resolveAlias(to) : to;
    const ExportKind kind = resolved != InvalidExportId
                                ? exports_[resolved].kind
                                : exports_[to].kind;
    if (component >= 0 && kind != ExportKind::Param)
      return refuseLink("component alias requires a parameter");

    auto &entryLinks = links_[from];
    entryLinks.link.target = to;
    entryLinks.link.component = component;
    if (!name.empty())
      entryLinks.link.name = std::string(name);
    else if (entryLinks.link.name.empty())
      entryLinks.link.name = exports_[to].name;
    exports_[from].kind = kind;
    if (kind == ExportKind::Action)
      entryLinks.own = [this, from](ActionContext &context,
                                    std::span<const Value> arguments) {
        invoke(from, context, arguments);
      };
    else
      entryLinks.own = {};
    auto &followers = links_[to].followers;
    if (std::ranges::find(followers, from) == followers.end())
      followers.push_back(from);
    exports_[from].linked = exports_[to].linked = true;
    std::erase(brokenLinks_, from);
    if (kind == ExportKind::Param)
      notify(from, ParamChange::Follow);
    return {};
  }

  ParamResult connect(ExportId from, ExportId to, std::string_view name,
                      bool announce,
                      const std::optional<ParamRange> *range = nullptr,
                      int8_t component = -1) {
    if (!live(from) || !live(to))
      return refuseLink(std::format("no export #{}", live(from) ? to : from));
    if (exports_[from].alias)
      return refuseLink("cannot link an alias; use addAlias");
    const ExportKind kind = exports_[from].kind;
    const std::string sourceName = exports_[from].name;
    const std::string targetName = exports_[to].name;
    const uint32_t sourceSlot = exports_[from].slot;
    const uint32_t targetSlot = exports_[to].slot;
    if (range && kind != ExportKind::Param)
      return reject(ParamError::Type,
                    "range requires an active numeric parameter");
    if (component >= 0 && kind != ExportKind::Param)
      return refuseLink("component link requires a parameter");
    if (kind != exports_[to].kind)
      return refuseLink(std::format("'{}' and '{}' are not of one kind",
                                    sourceName, targetName));
    for (ExportId at = to; at != InvalidExportId; at = targetOf(at))
      if (at == from)
        return refuseLink(std::format("'{}' would follow itself", sourceName));

    const bool record = announce && recording_ && kind == ExportKind::Param;
    NodeId owner = InvalidNodeId;
    uint64_t ownerGen = 0;
    std::string exportName;
    ParamSnapshot before;
    Value value;
    size_t destIndex = std::variant_npos;
    if (kind == ExportKind::Param) {
      writable(from);
      const Value rawTarget = this->value(to);
      const Value own = this->value(from);
      destIndex = own.index();
      std::string reason;
      if (!detail::coerceLinkValue(rawTarget, component, destIndex, value,
                                   reason))
        return refuseLink(std::format("'{}' is {}, '{}' is {}: {}", sourceName,
                                      detail::valueKind(own), targetName,
                                      detail::valueKind(rawTarget), reason));
      if (record) {
        owner = exports_[from].owner;
        ownerGen = ownerGeneration(owner);
        exportName = sourceName;
        before = captureSnapshot(from);
      }
      const Param &param = params_[sourceSlot];
      if (auto result = range ? replaceRange(from, *range, value)
                              : param.set(param.object, value);
          !result)
        return result;
      if (!live(from) || !live(to))
        return refuseLink("export removed during link");
    } else if (!sameArguments(actions_[sourceSlot], actions_[targetSlot])) {
      return refuseLink(std::format("'{}' and '{}' take other arguments",
                                    sourceName, targetName));
    }

    detach(from);
    auto &links = links_[from];
    links.link = {
        to, std::string(name.empty() ? std::string_view{targetName} : name),
        component};
    links.valueIndex = destIndex;
    if (kind == ExportKind::Action) // calls go to the target with no
                                    // check on the way of other calls
      links.own = std::exchange(
          actions_[exports_[from].slot].invoke,
          [this, to](ActionContext &context, std::span<const Value> arguments) {
            invoke(to, context, arguments);
          });
    links_[to].followers.push_back(from);
    exports_[from].linked = exports_[to].linked = true;
    if (kind == ExportKind::Param) {
      answered(from);
      if (range)
        notify(from, ParamChange::Range);
      if (announce && live(from))
        notify(from, ParamChange::Link);
      if (live(from))
        push(from, value);
      if (record && mutations_ && mutations_->recording()) {
        ParamSnapshot after =
            live(from) ? captureSnapshot(from) : ParamSnapshot{value, {}, {}};
        mutations_->emit(ParamMutation{
            from, owner, ownerGen, std::move(exportName), std::move(before),
            std::move(after), range != nullptr, true});
      }
    }
    return {};
  }

  /// `id` goes: it no longer follows anything, and those following it keep
  /// their last value with a broken link.
  [[gnu::cold, gnu::noinline]] void forget(ExportId id) {
    detach(id);
    const auto it = links_.find(id);
    if (it == links_.end())
      return;
    for (const ExportId follower : it->second.followers)
      if (const auto followed = links_.find(follower);
          followed != links_.end()) {
        followed->second.link.target = InvalidExportId;
        if (!exports_[follower].alias)
          restore(follower, followed->second);
        else
          notify(follower, ParamChange::Follow);
        if (exports_[follower].owner != exports_[id].owner) {
          // not when the node goes with its own links
          if (std::ranges::find(brokenLinks_, follower) == brokenLinks_.end())
            brokenLinks_.push_back(follower);
          Message::warning(
              "Exports",
              "'{}' follows '{}', which is gone: it keeps its last value",
              exports_[follower].name, followed->second.link.name);
        }
      }
    links_.erase(it);
    exports_[id].linked = false;
  }

  template <typename> static constexpr bool AlwaysFalse = false;

  template <typename T> struct OptionalArgument : std::false_type {
    using Type = std::remove_cvref_t<T>;
  };

  template <typename T>
  struct OptionalArgument<std::optional<T>> : std::true_type {
    using Type = T;
  };

  template <typename T>
  static constexpr bool IsOptionalArgument =
      OptionalArgument<std::remove_cvref_t<T>>::value;

  template <typename... Args>
  static consteval bool optionalArgumentsAreTrailing() {
    bool optionalSeen = false;
    bool valid = true;
    ((IsOptionalArgument<Args> ? optionalSeen = true
                               : valid = valid && !optionalSeen),
     ...);
    return valid;
  }

  template <typename... Args> static consteval size_t requiredArgumentCount() {
    return (size_t{0} + ... + (IsOptionalArgument<Args> ? 0 : 1));
  }

  template <typename T> static Value argumentType() {
    using U = typename OptionalArgument<std::remove_cvref_t<T>>::Type;

    if constexpr (std::is_same_v<U, Value>)
      return Value{}; // any value: an empty string pointer, the consumer passes
                      // what it parsed
    else if constexpr (std::is_same_v<U, std::string>)
      return Value{std::string{}};
    else if constexpr (std::is_same_v<U, bool>)
      return Value{false};
    else if constexpr (std::is_integral_v<U>)
      return Value{int64_t{0}};
    else if constexpr (std::is_floating_point_v<U>)
      return Value{0.0};
    else if constexpr (std::is_same_v<U, glm::vec2> ||
                       std::is_same_v<U, glm::vec3> ||
                       std::is_same_v<U, glm::vec4>)
      return Value{U{}};
    else
      static_assert(AlwaysFalse<U>, "Unsupported action argument type");
  }

  template <typename T>
  static std::remove_cvref_t<T> argument(std::span<const Value> arguments,
                                         size_t index) {
    using U = std::remove_cvref_t<T>;

    if constexpr (IsOptionalArgument<U>) {
      using ValueType = typename OptionalArgument<U>::Type;
      if (index >= arguments.size())
        return std::nullopt;
      if constexpr (std::is_same_v<ValueType, Value>)
        return U{arguments[index]};
      else
        return U{arguments[index].as<ValueType>()};
    } else if constexpr (std::is_same_v<U, Value>) {
      return arguments[index];
    } else {
      return arguments[index].as<U>();
    }
  }

  template <typename... Args, typename F, size_t... Indices>
  static void invokeCallback(F &callback, ActionContext &context,
                             std::span<const Value> arguments,
                             std::index_sequence<Indices...>) {
    if constexpr (std::is_invocable_v<F &, ActionContext &,
                                      std::remove_cvref_t<Args>...>)
      std::invoke(callback, context, argument<Args>(arguments, Indices)...);
    else if constexpr (std::is_invocable_v<F &, std::remove_cvref_t<Args>...>)
      std::invoke(callback, argument<Args>(arguments, Indices)...);
    else
      static_assert(AlwaysFalse<F>,
                    "Action callback does not match its declared arguments");
  }
};

/// A param being declared: its ExportId, plus rules and an own setter
/// (composition only).
template <typename T> class ParamBuild {
  Exports *exports_ = nullptr;
  ExportId id_ = InvalidExportId;

  TypedParam<T> &typed() {
    static_assert(std::is_default_constructible_v<T>,
                  "Rules and setters convert a value before it is applied: the "
                  "param type must be default-constructible");
    return exports_->template typedParam<T>(id_);
  }

public:
  ParamBuild(Exports &exports, ExportId id) : exports_(&exports), id_(id) {}
  ParamBuild(const ParamBuild &) = delete;
  ParamBuild &operator=(const ParamBuild &) = delete;
  ParamBuild(ParamBuild &&other) noexcept
      : exports_(std::exchange(other.exports_, nullptr)),
        id_(std::exchange(other.id_, InvalidExportId)) {}
  ParamBuild &operator=(ParamBuild &&) = delete;

  operator ExportId() const noexcept { return id_; }
  ExportId id() const noexcept { return id_; }

  /// Accept only [min, max], both ends included; NaN never.
  ParamBuild &range(T min, T max)
    requires TypedParam<T>::Ordered
  {
    if (!(min <= max))
      throw Exception<ParamBuild>("Empty range [{}, {}]", min, max);
    typed().bounds = std::pair{min, max};
    return *this;
  }

  ParamBuild &choices(std::vector<T> values)
    requires std::equality_comparable<T>
  {
    if (values.empty())
      throw Exception<ParamBuild>("No choices for export #{}", id_);
    typed().choices = std::move(values);
    return *this;
  }

  /// A question with these choices: pending choices list it until it is
  /// answered by a write.
  ParamBuild &awaits() {
    exports_->await(id_);
    return *this;
  }

  ParamBuild &maxLength(size_t length)
    requires std::same_as<T, std::string>
  {
    typed().maxLength = length;
    return *this;
  }

  /// Apply a value that passed the rules, or refuse it; runs on the owner's
  /// thread.
  ParamBuild &setter(std::function<ParamResult(const T &)> apply) {
    typed().setter = std::move(apply);
    return *this;
  }

  /// Attach an opaque unit identifier (0 = unitless) to this param.
  ParamBuild &unit(uint16_t unitId) {
    exports_->setUnit(id_, unitId);
    return *this;
  }

  /// Intern and attach a unit symbol to this param.
  ParamBuild &unit(std::string_view symbol) {
    exports_->setUnit(id_, symbol);
    return *this;
  }

  /// Mark this param as locked by default (soft guard; unlockable via
  /// setLocked).
  ParamBuild &locked(bool value = true) {
    exports_->lock(id_, value);
    return *this;
  }

  /// Watch a Revision counter updated from another thread so maintain()
  /// notifies observers and followers on change.
  ParamBuild &watch(const Revision &revision) {
    exports_->watch(id_, revision);
    return *this;
  }

  /// Follow another param of the same node by default (`scene = &bg` or
  /// `x = &pos.x`) until a value of its own is written.
  ParamBuild &follows(std::string_view name) {
    const Export *self = exports_->get(id_);
    if (!self)
      throw Exception<ParamBuild>("Export #{} does not exist", id_);
    const std::string selfName = self->name;
    const NodeId owner = self->owner;
    int8_t component = -1;
    ExportId target = exports_->find(owner, name);
    if (target == InvalidExportId) {
      std::string_view base = name;
      component = detail::parseComponentSuffix(base);
      if (component >= 0)
        target = exports_->find(owner, base);
    }
    if (target == InvalidExportId)
      throw Exception<ParamBuild>(
          "'{}' follows '{}', which the node does not export", selfName, name);
    if (auto result = exports_->follow(id_, target, name, component); !result)
      throw Exception<ParamBuild>("'{}' cannot follow '{}': {}", selfName, name,
                                  result.rejection().message);
    return *this;
  }
};

} // namespace Lattice
