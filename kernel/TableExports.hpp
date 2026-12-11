#pragma once

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include <Lattice/kernel/NodeViews.hpp>
#include <lattice-tools/Exception.hpp>
#include <lattice-tools/TableAPI.hpp>

namespace Lattice {
namespace detail {

template <class T, class Get>
void exportTable(const ObjectBuild<T> &owner, Get getTable) {
  auto object = owner.ref();
  auto &runtime = *detail::RuntimeAccess::of(object);
  ::NodeBuild node{object.id(), runtime};
  node.action("view", [object, getTable](ActionContext &context) {
    const Table &self = getTable(*object);
    context.present(self);
  });
  node.action("addRow", [object, getTable](ActionContext &context) {
    Table &self = getTable(*object);
    context.emit(Value{static_cast<int64_t>(self.addRow())});
  });
  node.action("columns", [object, getTable](ActionContext &context) {
    const Table &self = getTable(*object);
    Array columns;
    columns.reserve(self.columns());
    for (size_t index = 0; index < self.columns(); ++index) {
      const ColumnView column = self.column(index);
      const std::string_view unit = self.columnUnit(index);
      Object entry{{"name", Value{std::string(column.name())}},
                   {"type", Value{std::string(column.type().name)}},
                   {"readable", Value{self.columnReadable(index)}},
                   {"editable", Value{self.columnEditable(index)}}};
      if (!unit.empty())
        entry.emplace("unit", Value{std::string(unit)});
      columns.push_back(Value{std::move(entry)});
    }
    context.emit(Value{std::move(columns)});
  });
  node.action<int64_t, int64_t>(
      "rows",
      [object, getTable](ActionContext &context, int64_t first, int64_t count) {
        const Table &self = getTable(*object);
        const size_t total = self.rows();
        const size_t begin = size_t(std::max<int64_t>(first, 0));
        const size_t want = size_t(std::max<int64_t>(count, 0));
        Array rows = self.readRows(begin, want);
        context.emit(Value{Object{{"total", Value{static_cast<int64_t>(total)}},
                                  {"rows", Value{std::move(rows)}}}});
      },
      {"first", "count"});
  node.action<int64_t, std::string, Value>(
      "set",
      [object, getTable](ActionContext &context, int64_t row,
                         const std::string &column, const Value &value) {
        Table &self = getTable(*object);
        const auto index = self.findColumn(column);
        if (!index)
          throw Exception<Table>("Column '{}' not found", column);
        if (row < 0 || size_t(row) >= self.rows())
          throw Exception<Table>("Row {} is out of range [0, {})", row,
                                 self.rows());
        const bool readable = self.columnReadable(*index);
        const bool record =
            detail::recordingMutations(*detail::RuntimeAccess::of(object));
        Value before =
            record && readable ? self.cell(*index, size_t(row)) : Value{};
        self.set(*index, size_t(row), value);
        if (record) {
          Value after = readable ? self.cell(*index, size_t(row)) : value;
          context.recordMutation(
              TableCellMutation{object.id(), object.generation(), row, column,
                                std::move(before), std::move(after)});
        }
      },
      {"row", "column", "value"});
}

} // namespace detail

/// Composition helper: export the common Table actions of a concrete object.
/// Table itself is a plain contract and does not register anything. The actions
/// run where the object's exports run (executeOn), so a consumer reads and
/// writes cells as values:
///   view                    the table itself (ActionView), for a consumer on
///   the owner's thread addRow                  a new row, its index columns
///   [{name, type, readable, editable, unit?}] rows(first, count)      {total,
///   rows:
///   [[cell…]…]}; a cell without a value form is null set(row, column, value) a
///   cell from a value (Table::set)
template <std::derived_from<Table> T>
void exportTable(const ObjectBuild<T> &table) {
  detail::exportTable(table, [](T &object) -> Table & { return object; });
}

/// Export a Table adapter bound to an owner object that does not inherit Table
/// itself.
template <class T>
void exportTable(const ObjectBuild<T> &owner, std::shared_ptr<Table> table) {
  if (!table)
    throw Exception<Table>("exportTable requires a non-null table");
  detail::exportTable(
      owner, [table = std::move(table)](T &) -> Table & { return *table; });
}

} // namespace Lattice
