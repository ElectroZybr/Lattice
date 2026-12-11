#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include <array>
#include <concepts>
#include <string>
#include <vector>

#include <lattice-tools/Exception.hpp>
#include <lattice-tools/TypeName.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

class Table;

/**
 * Column payload encoding in `Table::readBinaryWindow`.
 *
 * Buffer layout (all multibyte values little-endian, every section 8-byte
 * aligned):
 * - Header: `uint32 totalRows, firstRow, rowCount, colCount`, followed by
 *   `uint8 colTypes[colCount]` padded with zero bytes to an 8-byte boundary.
 * - For each column `0..colCount-1`, padded to an 8-byte boundary:
 *   - `Null`: 0 bytes
 *   - `F32` / `I32` / `U32`: `rowCount` elements (4 bytes each)
 *   - `F64` / `I64`: `rowCount` elements (8 bytes each)
 *   - `Bool`: `rowCount` bytes (0 or 1)
 *   - `Rgba8`: `rowCount * 4` bytes (`r, g, b, a`)
 *   - `Utf8`: `uint32 offsets[rowCount + 1]` followed by `offsets[rowCount]`
 * UTF-8 bytes
 */
enum class BinaryColumnType : uint8_t {
  Null = 0,
  F32 = 1,
  F64 = 2,
  I32 = 3,
  U32 = 4,
  I64 = 5,
  Bool = 6,
  Rgba8 = 7,
  Utf8 = 8,
};

/**
 * How a cell of type T reads as a Value and is made from one: the form in which
 * inspectors, the CLI and loaders see a cell without knowing its C++ type.
 *
 * A specialization provides `static Value toValue(const T&)` and `static T
 * fromValue(const Value&)`; fromValue throws with a readable message when the
 * value does not fit. Declare it next to T, before any tableType<T>(): the
 * column type remembers whether T had it. Without one the column keeps its
 * bytes only and Table::cell / Table::set refuse it.
 */
template <typename T> struct CellTraits;

template <typename T>
concept CellValue = requires(const T &cell, const Value &value) {
  { CellTraits<T>::toValue(cell) } -> std::convertible_to<Value>;
  { CellTraits<T>::fromValue(value) } -> std::convertible_to<T>;
};

struct TableType {
  std::string_view name;
  size_t size = 0;
  size_t alignment = 0;
  /// Copy-assigns one cell from another of this type; null for types that
  /// cannot be assigned.
  void (*assign)(void *target, const void *source) = nullptr;
  /// The cell as a Value (CellTraits); null when the type has none.
  Value (*read)(const void *element) = nullptr;
  /// A cell from a Value through Table::write (CellTraits); null when the type
  /// has none.
  void (*write)(Table &table, size_t column, size_t row,
                const Value &value) = nullptr;

  template <typename T> bool is() const noexcept;

  /// Types are equal by name and layout: the conversions follow from the type.
  friend bool operator==(const TableType &left,
                         const TableType &right) noexcept {
    return left.name == right.name && left.size == right.size &&
           left.alignment == right.alignment;
  }
};

/// Defined after Table: the conversions write through it.
template <typename T> constexpr TableType tableType() noexcept;

template <typename T> bool TableType::is() const noexcept {
  return *this == tableType<T>();
}

template <> struct CellTraits<bool> {
  static Value toValue(bool cell) { return Value{cell}; }
  static bool fromValue(const Value &value) {
    if (!value.is<bool>())
      throw Exception<TableType>("expected a bool");
    return value.get<bool>();
  }
};

template <typename T>
  requires(std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char>)
struct CellTraits<T> {
  static Value toValue(T cell) {
    if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(int64_t))
      if (cell > uint64_t(std::numeric_limits<int64_t>::max()))
        return Value{static_cast<double>(cell)};
    return Value{static_cast<int64_t>(cell)};
  }
  static T fromValue(const Value &value) {
    if (!value.is<int64_t>())
      throw Exception<TableType>("expected an integer");
    const int64_t number = value.get<int64_t>();
    if (number < int64_t(std::numeric_limits<T>::min()) ||
        (number > 0 &&
         uint64_t(number) > uint64_t(std::numeric_limits<T>::max())))
      throw Exception<TableType>("{} does not fit '{}'", number, typeKey<T>());
    return static_cast<T>(number);
  }
};

template <std::floating_point T> struct CellTraits<T> {
  static Value toValue(T cell) {
    if constexpr (std::is_same_v<T, float>)
      return Value{shortest(cell)};
    else
      return Value{static_cast<double>(cell)};
  }
  static T fromValue(const Value &value) {
    if (value.is<double>())
      return static_cast<T>(value.get<double>());
    if (value.is<int64_t>())
      return static_cast<T>(value.get<int64_t>());
    throw Exception<TableType>("expected a number");
  }
};

template <> struct CellTraits<std::string> {
  static Value toValue(const std::string &cell) { return Value{cell}; }
  static std::string fromValue(const Value &value) {
    if (!value.is<std::string>())
      throw Exception<TableType>("expected a string");
    return value.get<std::string>();
  }
};

/// Text of fixed capacity: up to the first zero, at most N - 1 characters.
template <size_t N> struct CellTraits<std::array<char, N>> {
  static Value toValue(const std::array<char, N> &cell) {
    size_t length = 0;
    while (length < N && cell[length] != '\0')
      ++length;
    return Value{std::string(cell.data(), length)};
  }
  static std::array<char, N> fromValue(const Value &value) {
    if (!value.is<std::string>())
      throw Exception<TableType>("expected a string");
    const auto &text = value.require<std::string>();
    if (text.size() >= N)
      throw Exception<TableType>("'{}' is longer than {} characters", text,
                                 N - 1);
    std::array<char, N> result{};
    std::copy(text.begin(), text.end(), result.begin());
    return result;
  }
};

/// A vector from its own Value or from an array of N numbers.
template <int N> struct CellTraits<glm::vec<N, float>> {
  using Vector = glm::vec<N, float>;
  static Value toValue(const Vector &cell) { return Value{cell}; }
  static Vector fromValue(const Value &value) {
    if (value.is<Vector>())
      return value.get<Vector>();
    if (value.is<Array>()) {
      const auto &items = value.require<Array>();
      if (items.size() == size_t(N)) {
        Vector result{};
        for (int i = 0; i < N; ++i)
          result[i] = CellTraits<float>::fromValue(items[size_t(i)]);
        return result;
      }
    }
    throw Exception<TableType>("expected {} numbers", N);
  }
};

/**
 * A non-owning view of one contiguous table column.
 *
 * The view and all spans obtained from it are invalidated when the table is
 * structurally changed or resized.
 */
class ColumnView {
public:
  ColumnView() = default;

  ColumnView(std::string_view name, TableType type, const void *data,
             size_t size, size_t stride) noexcept
      : name_(name), type_(type), data_(data), size_(size), stride_(stride) {}

  std::string_view name() const noexcept { return name_; }
  TableType type() const noexcept { return type_; }
  size_t size() const noexcept { return size_; }
  size_t stride() const noexcept { return stride_; }
  bool empty() const noexcept { return size_ == 0; }

  const void *element(size_t row) const {
    requireHost();
    if (row >= size_)
      throw Exception<ColumnView>("Row {} is out of range [0, {})", row, size_);

    return static_cast<const std::byte *>(data_) + row * stride_;
  }

  template <typename T> std::span<const T> values() const {
    using Value = std::remove_cv_t<T>;
    requireHost();
    if (!type_.is<Value>())
      throw Exception<ColumnView>("Column '{}' contains '{}', requested '{}'",
                                  name_, type_.name, typeKey<Value>());
    if (stride_ != sizeof(Value))
      throw Exception<ColumnView>("Column '{}' is not contiguous", name_);

    return {static_cast<const Value *>(data_), size_};
  }

  /// False for columns that live elsewhere (a GPU table): data is not
  /// addressable here.
  bool hostAccessible() const noexcept {
    return data_ != nullptr || size_ == 0;
  }

private:
  void requireHost() const {
    if (!hostAccessible())
      throw Exception<ColumnView>("Column '{}' is not host-accessible", name_);
  }

  std::string_view name_;
  TableType type_;
  const void *data_ = nullptr;
  size_t size_ = 0;
  size_t stride_ = 0;
};

/**
 * Runtime contract for tabular data.
 *
 * Implementations own storage and typed mutation APIs. The common contract
 * exposes schema, non-owning column views and row growth.
 */
class Table {
public:
  Table() = default;
  virtual ~Table() = default;

  virtual size_t rows() const noexcept = 0;
  virtual size_t columns() const noexcept = 0;
  virtual ColumnView column(size_t index) const = 0;
  virtual void resize(size_t rows) = 0;

  virtual bool columnReadable(size_t index) const {
    const ColumnView view = column(index);
    return view.type().read != nullptr && view.hostAccessible();
  }

  virtual bool columnEditable(size_t index) const {
    return column(index).type().write != nullptr;
  }

  /// Native unit symbol of a column (empty when dimensionless or unspecified).
  virtual std::string_view columnUnit(size_t /*index*/) const { return {}; }

  /// Monotonic non-zero snapshot version that changes when table contents or
  /// schema change; 0 means the table does not track a version stamp.
  virtual uint64_t stamp() const noexcept { return 0; }

  size_t addRow() { return addRows(1); }

  template <typename... Values>
    requires(sizeof...(Values) > 0)
  size_t addRow(Values &&...values) {
    if (sizeof...(Values) != columns())
      throw Exception<Table>("Row contains {} values, table has {} columns",
                             sizeof...(Values), columns());

    validateRow<0, Values...>();
    const size_t row = addRow();

    try {
      assignRow<0>(row, std::forward<Values>(values)...);
    } catch (...) {
      resize(row);
      throw;
    }

    return row;
  }

  size_t addRows(size_t count) {
    const size_t first = rows();
    if (count > std::numeric_limits<size_t>::max() - first)
      throw Exception<Table>("Row count overflow");
    resize(first + count);
    return first;
  }

  std::optional<size_t> findColumn(std::string_view name) const {
    for (size_t index = 0; index < columns(); ++index) {
      if (column(index).name() == name)
        return index;
    }
    return std::nullopt;
  }

  ColumnView column(std::string_view name) const {
    const auto index = findColumn(name);
    if (!index)
      throw Exception<Table>("Column '{}' not found", name);
    return column(*index);
  }

  /// One cell from the bytes of a value of the column's type (checked like
  /// ColumnView::values): the way a loader that knows only the contract fills a
  /// table. `value` points to an object of that type.
  void write(size_t column, size_t row, const void *value, TableType type) {
    const ColumnView target = this->column(column);
    if (target.type() != type)
      throw Exception<Table>("Column '{}' contains '{}', written '{}'",
                             target.name(), target.type().name, type.name);
    if (row >= rows())
      throw Exception<Table>("Row {} is out of range [0, {})", row, rows());
    writeElement(column, row, value);
  }

  /// The cell as a Value (CellTraits of the column type).
  virtual Value cell(size_t column, size_t row) const {
    const ColumnView view = this->column(column);
    if (!view.type().read)
      throw Exception<Table>("Column '{}' of '{}' has no value form",
                             view.name(), view.type().name);
    return view.type().read(view.element(row));
  }

  /// A window of rows as Values; non-readable cells produce empty Value{}.
  virtual Array readRows(size_t first, size_t count) const {
    const size_t total = rows();
    const size_t begin = std::min(total, first);
    const size_t end = begin + std::min(total - begin, count);
    const size_t cols = columns();
    std::vector<bool> readable(cols);
    for (size_t c = 0; c < cols; ++c)
      readable[c] = columnReadable(c);
    Array result;
    result.reserve(end - begin);
    for (size_t r = begin; r < end; ++r) {
      Array cells;
      cells.reserve(cols);
      for (size_t c = 0; c < cols; ++c)
        cells.push_back(readable[c] ? cell(c, r) : Value{});
      result.push_back(Value{std::move(cells)});
    }
    return result;
  }

  /**
   * Read a window of rows directly into a compact, 8-byte-aligned binary
   * buffer.
   *
   * Returns `true` if binary reads are supported; when `stamp` already matches
   * the current snapshot stamp, `out` is cleared and `true` is returned so the
   * caller can skip sending unchanged data. Returns `false` if unavailable.
   */
  virtual bool readBinaryWindow(size_t first, size_t count,
                                std::vector<std::byte> &out,
                                uint64_t &stamp) const {
    (void)first;
    (void)count;
    (void)stamp;
    out.clear();
    return false;
  }

  /// The cell from a Value (CellTraits of the column type) through write(): the
  /// table checks it as any write.
  void set(size_t column, size_t row, const Value &value) {
    const ColumnView view = this->column(column);
    if (!view.type().write)
      throw Exception<Table>("Column '{}' of '{}' has no value form",
                             view.name(), view.type().name);
    if (!columnEditable(column))
      throw Exception<Table>("Column '{}' is read-only", view.name());
    if (row >= rows())
      throw Exception<Table>("Row {} is out of range [0, {})", row, rows());
    try {
      view.type().write(*this, column, row, value);
    } catch (const std::exception &error) {
      throw Exception<Table>("Column '{}', row {}: {}", view.name(), row,
                             error.what());
    }
  }

protected:
  virtual void *mutableElement(size_t column, size_t row) = 0;

  /// One cell from an object of the column type, from write().
  virtual void writeElement(size_t column, size_t row, const void *value) {
    const TableType type = this->column(column).type();
    if (type.assign)
      type.assign(mutableElement(column, row), value);
    else
      std::memcpy(mutableElement(column, row), value, type.size);
    written(column, row);
  }

  /// After every write of a cell — write() or a typed addRow(): a table that
  /// indexes a column (named rows) follows its writes here.
  virtual void written(size_t /*column*/, size_t /*row*/) {}

private:
  template <size_t Index> void validateRow() const {}

  template <size_t Index, typename First, typename... Rest>
  void validateRow() const {
    using Value = std::remove_cvref_t<First>;
    const ColumnView target = column(Index);
    if (!target.type().template is<Value>())
      throw Exception<Table>("Column '{}' contains '{}', row value is '{}'",
                             target.name(), target.type().name,
                             typeKey<Value>());

    if constexpr (sizeof...(Rest) > 0)
      validateRow<Index + 1, Rest...>();
  }

  template <size_t Index> void assignRow(size_t) {}

  template <size_t Index, typename First, typename... Rest>
  void assignRow(size_t row, First &&first, Rest &&...rest) {
    using Value = std::remove_cvref_t<First>;
    *static_cast<Value *>(mutableElement(Index, row)) =
        std::forward<First>(first);
    written(Index, row);

    if constexpr (sizeof...(Rest) > 0)
      assignRow<Index + 1>(row, std::forward<Rest>(rest)...);
  }
};

template <typename T> constexpr TableType tableType() noexcept {
  using Cell = std::remove_cv_t<T>;
  static_assert(std::is_object_v<Cell>);
  TableType type{.name = typeKey<Cell>(),
                 .size = sizeof(Cell),
                 .alignment = alignof(Cell)};
  if constexpr (std::is_copy_assignable_v<Cell>)
    type.assign = [](void *target, const void *source) {
      *static_cast<Cell *>(target) = *static_cast<const Cell *>(source);
    };
  if constexpr (CellValue<Cell>) {
    type.read = [](const void *element) -> Value {
      return CellTraits<Cell>::toValue(*static_cast<const Cell *>(element));
    };
    type.write = [](Table &table, size_t column, size_t row,
                    const Value &value) {
      const Cell cell = CellTraits<Cell>::fromValue(value);
      table.write(column, row, &cell, tableType<Cell>());
    };
  }
  return type;
}

} // namespace Lattice
