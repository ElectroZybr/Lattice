#include <string>
#include <thread>

#include <Lattice/Lattice.hpp>
#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

namespace Lattice {
namespace {

struct Particle {
  int species = 0;
  double charge = 0.0;

  friend bool operator==(const Particle &, const Particle &) = default;
};

template <typename F> bool throws(F &&action) {
  try {
    action();
  } catch (const std::exception &) {
    return true;
  }
  return false;
}

struct WorkerQueue {
  template <class F> void call(F &&work) {
    std::exception_ptr failure;
    std::thread worker([&] {
      try {
        work();
      } catch (...) {
        failure = std::current_exception();
      }
    });
    worker.join();
    if (failure)
      std::rethrow_exception(failure);
  }
};

} // namespace

TEST(Table_BasicTableStoresTypedColumns, RuntimeFixture,
     "BasicTable должна хранить типизированные колонки без преобразования в "
     "Value.") {
  BasicTable table;
  table.resize(2);
  table.addColumn<std::string>("name");
  table.addColumn<double>("mass");

  table.values<std::string>("name")[0] = "H";
  table.values<std::string>("name")[1] = "He";
  table.values<double>("mass")[0] = 1.008;
  table.values<double>("mass")[1] = 4.003;

  const Table &view = table;
  REQUIRE(view.rows() == 2);
  REQUIRE(view.columns() == 2);
  REQUIRE(view.column("name").type().is<std::string>());
  REQUIRE(view.column("name").values<std::string>()[1] == "He");
  REQUIRE(view.column("mass").values<double>()[0] == 1.008);
}

TEST(Table_BasicTableAcceptsCustomTypes, RuntimeFixture,
     "Таблица ядра не должна ограничивать данные закрытым набором типов.") {
  BasicTable table;
  table.resize(1);
  table.addColumn<Particle>("particle");
  table.values<Particle>("particle")[0] = {.species = 8, .charge = -2.0};

  const auto column = static_cast<const Table &>(table).column(0);
  REQUIRE(column.type().is<Particle>());
  REQUIRE(column.values<Particle>()[0] == (Particle{8, -2.0}));
}

TEST(Table_CompositionExportsViewAction, RuntimeFixture,
     "exportTable должен добавлять view объекту таблицы в композиции.") {
  auto root = fixture.build(fixture.root);
  auto table = root.emplace<BasicTable, Table>("results");
  exportTable(table);
  const NodeId node = table.id();

  const ExportId view = fixture.run_ctx.nodes.exports.find(node, "view");
  REQUIRE(view != InvalidExportId);

  ActionContext context{node};
  fixture.run_ctx.nodes.exports.invoke(view, context);

  REQUIRE(context.output().size() == 1);
  const auto &output = std::get<ActionView>(context.output().front());
  REQUIRE(output.is<Table>());
  REQUIRE(&output.as<Table>() == static_cast<Table *>(table.get()));
}

TEST(Table_CompositionAddsRows, RuntimeFixture,
     "Table должен добавлять строки через общий API и export из композиции.") {
  auto root = fixture.build(fixture.root);
  auto built = root.emplace<BasicTable, Table>("results");
  exportTable(built);
  const NodeId node = built.id();
  Table *table = built.get();

  REQUIRE(table->addRows(2) == 0);
  REQUIRE(table->addRow() == 2);
  REQUIRE(table->rows() == 3);

  const ExportId addRow = fixture.run_ctx.nodes.exports.find(node, "addRow");
  REQUIRE(addRow != InvalidExportId);

  ActionContext context{node};
  fixture.run_ctx.nodes.exports.invoke(addRow, context);
  REQUIRE(table->rows() == 4);
  REQUIRE(std::get<Value>(context.output().front()).get<int64_t>() == 3);
}

TEST(Table_PlainTableHasNoExports, RuntimeFixture,
     "Table без exportTable не должен сам регистрировать действия.") {
  auto root = fixture.build(fixture.root);
  auto table = root.emplace<BasicTable, Table>("plain");
  REQUIRE(fixture.run_ctx.nodes.exports.find(table.id(), "view") ==
          InvalidExportId);
  REQUIRE(fixture.run_ctx.nodes.exports.find(table.id(), "addRow") ==
          InvalidExportId);
}

TEST(Table_BaseAddsTypedRows, RuntimeFixture,
     "Table::addRow должен записывать типизированные значения без Value.") {
  BasicTable table;
  table.addColumn<std::string>("name");
  table.addColumn<double>("mass");
  table.addColumn<Particle>("particle");

  Table &generic = table;
  const size_t row =
      generic.addRow(std::string{"O"}, 15.999, Particle{8, -2.0});

  REQUIRE(row == 0);
  REQUIRE(table.values<std::string>("name")[0] == "O");
  REQUIRE(table.values<double>("mass")[0] == 15.999);
  REQUIRE(table.values<Particle>("particle")[0] == (Particle{8, -2.0}));
}

TEST(Table_CellsReadAndWriteAsValues, RuntimeFixture,
     "Table::cell/set должны переводить ячейки стандартных типов в Value и "
     "обратно с проверкой.") {
  BasicTable table;
  table.addColumn<std::string>("name");
  table.addColumn<float>("mass");
  table.addColumn<uint8_t>("charge");
  table.addColumn<std::array<char, 4>>("code");
  table.addColumn<glm::vec3>("position");
  table.addColumn<Particle>("particle");
  table.addRows(1);

  table.set(0, 0, Value{"O"});
  table.set(1, 0, Value{int64_t{16}});
  table.set(2, 0, Value{int64_t{200}});
  table.set(3, 0, Value{"abc"});
  table.set(4, 0, Value{Array{Value{1.0}, Value{int64_t{2}}, Value{3.5}}});

  REQUIRE(table.cell(0, 0).get<std::string>() == "O");
  REQUIRE(table.cell(1, 0).get<double>() == 16.0);
  REQUIRE(table.cell(2, 0).get<int64_t>() == 200);
  REQUIRE(table.cell(3, 0).get<std::string>() == "abc");
  REQUIRE(table.cell(4, 0).get<glm::vec3>() == glm::vec3(1.0f, 2.0f, 3.5f));
  table.set(1, 0, Value{0.01});
  REQUIRE(table.cell(1, 0).get<double>() == 0.01);

  REQUIRE(throws([&] { table.set(2, 0, Value{int64_t{256}}); }));
  REQUIRE(throws([&] { table.set(2, 0, Value{"x"}); }));
  REQUIRE(throws([&] { table.set(3, 0, Value{"abcd"}); }));
  REQUIRE(throws([&] { table.set(5, 0, Value{int64_t{1}}); }));
  REQUIRE(throws([&] { table.cell(5, 0); }));
  REQUIRE(table.cell(2, 0).get<int64_t>() == 200);
  REQUIRE(table.column(5).type().read == nullptr);
}

TEST(Table_CompositionReadsAndWritesCells, RuntimeFixture,
     "exportTable должен отдавать колонки и окно строк значениями и писать "
     "ячейку через set.") {
  auto root = fixture.build(fixture.root);
  auto built = root.emplace<BasicTable, Table>("kinds");
  built->addColumn<std::string>("name");
  built->addColumn<double>("radius");
  built->addColumn<Particle>("particle");
  exportTable(built);
  const NodeId node = built.id();
  built->addRows(3);
  built->set(0, 2, Value{"C"});

  auto &exports = fixture.run_ctx.nodes.exports;
  const auto call = [&](std::string_view name, std::vector<Value> arguments) {
    ActionContext context{node};
    exports.invoke(exports.find(node, name), context, arguments);
    return context.output().empty() ? Value{}
                                    : std::get<Value>(context.output().front());
  };

  const auto columns = call("columns", {}).get<Array>();
  REQUIRE(columns.size() == 3);
  REQUIRE(columns[1].get<Object>().at("name").get<std::string>() == "radius");
  REQUIRE(columns[1].get<Object>().at("editable").get<bool>());
  REQUIRE(!columns[2].get<Object>().at("editable").get<bool>());

  REQUIRE(exports.resolve(exports.find(node, "set")).argumentTypes[2].index() ==
          Value{}.index());
  call("set", {Value{int64_t{1}}, Value{"radius"}, Value{0.5}});
  REQUIRE(built->values<double>("radius")[1] == 0.5);
  REQUIRE(throws([&] {
    call("set", {Value{int64_t{1}}, Value{"radius"}, Value{"wide"}});
  }));
  REQUIRE(throws(
      [&] { call("set", {Value{int64_t{9}}, Value{"radius"}, Value{1.0}}); }));

  const auto window =
      call("rows", {Value{int64_t{1}}, Value{int64_t{5}}}).get<Object>();
  REQUIRE(window.at("total").get<int64_t>() == 3);
  const auto rows = window.at("rows").get<Array>();
  REQUIRE(rows.size() == 2);
  REQUIRE(rows[0].get<Array>()[1].get<double>() == 0.5);
  REQUIRE(rows[1].get<Array>()[0].get<std::string>() == "C");
  REQUIRE(std::get<StringPtr>(rows[0].get<Array>()[2]) == nullptr);
}

TEST(Table_CellMutationOnSetAndExecuteOn, RuntimeFixture,
     "exportTable::set должен публиковать TableCellMutation (и с executeOn — "
     "на потоке вызывающего).") {
  auto root = fixture.build(fixture.root);
  auto queue = root.emplace<WorkerQueue>("queue");
  auto built = root.emplace<BasicTable, Table>("kinds");
  built->addColumn<std::string>("name");
  built->addColumn<float>("radius");
  built->addRows(2);
  built->set(0, 0, Value{"H"});
  built->set(1, 0, Value{1.0});
  built.executeOn(queue);
  exportTable(built);
  const NodeId node = built.id();

  auto &exports = fixture.run_ctx.nodes.exports;
  auto &mutations = fixture.run_ctx.nodes.mutations;
  const auto callerThread = std::this_thread::get_id();
  std::vector<TableCellMutation> recorded;
  std::thread::id observedThread;
  double rowsSaw = -1.0;

  const auto token = mutations.observe([&](const MutationEvent &event) {
    if (const auto *cell = std::get_if<TableCellMutation>(&event)) {
      observedThread = std::this_thread::get_id();
      ActionContext ctx{node};
      const std::vector<Value> rowArgs{Value{cell->row}, Value{int64_t{1}}};
      exports.invoke(exports.find(node, "rows"), ctx, rowArgs);
      const auto window = std::get<Value>(ctx.output().front()).get<Object>();
      rowsSaw = window.at("rows").get<Array>()[0].get<Array>()[1].get<double>();
      recorded.push_back(*cell);
    }
  });

  const auto setExport = exports.find(node, "set");
  {
    ActionContext ctx{node};
    const std::vector<Value> args{Value{int64_t{0}}, Value{"radius"},
                                  Value{0.01}};
    exports.invoke(setExport, ctx, args);
  }
  REQUIRE(recorded.size() == 1);
  REQUIRE(observedThread == callerThread);
  REQUIRE(recorded[0].node == node);
  REQUIRE(recorded[0].generation ==
          fixture.run_ctx.nodes.registry.generation(node));
  REQUIRE(recorded[0].row == 0);
  REQUIRE(recorded[0].column == "radius");
  REQUIRE(recorded[0].before.get<double>() == 1.0);
  REQUIRE(recorded[0].after.get<double>() == 0.01);
  REQUIRE(rowsSaw == 0.01);

  REQUIRE(throws([&] {
    ActionContext ctx{node};
    const std::vector<Value> args{Value{int64_t{0}}, Value{"radius"},
                                  Value{"wide"}};
    exports.invoke(setExport, ctx, args);
  }));
  REQUIRE(recorded.size() == 1);

  {
    auto suppress = mutations.suppress();
    ActionContext ctx{node};
    const std::vector<Value> args{Value{int64_t{0}}, Value{"radius"},
                                  Value{2.5}};
    exports.invoke(setExport, ctx, args);
  }
  REQUIRE(recorded.size() == 1);

  mutations.unobserve(token);
}

TEST(Table_NonFlatAdapterAndExportTableOverload, RuntimeFixture,
     "exportTable(owner, shared_ptr<Table>) должна работать с не-плоской "
     "таблицей через readRows/cell/columnReadable.") {
  struct ChunkedTable final : Table {
    std::vector<double> values{1.5, 2.5, 3.5};
    mutable int batchCalls = 0;
    size_t rows() const noexcept override { return values.size(); }
    size_t columns() const noexcept override { return 2; }
    ColumnView column(size_t index) const override {
      if (index == 0)
        return {"mass", tableType<double>(), nullptr, values.size(),
                sizeof(double)};
      return {"opaque", tableType<double>(), nullptr, values.size(),
              sizeof(double)};
    }
    void resize(size_t newRows) override { values.resize(newRows); }
    bool columnReadable(size_t index) const override { return index == 0; }
    bool columnEditable(size_t index) const override { return index == 0; }
    Value cell(size_t column, size_t row) const override {
      if (column != 0)
        throw Exception<ChunkedTable>("unreadable");
      return Value{values.at(row)};
    }
    Array readRows(size_t first, size_t count) const override {
      ++batchCalls;
      const size_t begin = std::min(values.size(), first);
      const size_t end = begin + std::min(values.size() - begin, count);
      Array out;
      for (size_t r = begin; r < end; ++r)
        out.push_back(Value{Array{Value{values[r]}, Value{}}});
      return out;
    }

  protected:
    void *mutableElement(size_t, size_t) override {
      throw Exception<ChunkedTable>("not flat");
    }
    void writeElement(size_t column, size_t row, const void *value) override {
      if (column != 0)
        throw Exception<ChunkedTable>("read-only");
      values.at(row) = *static_cast<const double *>(value);
    }
  };
  struct DummyOwner {
    int tag = 7;
  };

  auto root = fixture.build(fixture.root);
  auto queue = root.emplace<WorkerQueue>("queue");
  auto owner = root.emplace<DummyOwner>("atoms");
  owner.executeOn(queue);
  auto adapter = std::make_shared<ChunkedTable>();
  exportTable(owner, adapter);
  const NodeId node = owner.id();

  auto &exports = fixture.run_ctx.nodes.exports;
  auto &mutations = fixture.run_ctx.nodes.mutations;
  std::vector<TableCellMutation> recorded;
  const auto token = mutations.observe([&](const MutationEvent &event) {
    if (const auto *cell = std::get_if<TableCellMutation>(&event))
      recorded.push_back(*cell);
  });

  const auto call = [&](std::string_view name, std::vector<Value> args) {
    ActionContext ctx{node};
    exports.invoke(exports.find(node, name), ctx, args);
    return std::get<Value>(ctx.output().front());
  };

  const auto cols = call("columns", {}).get<Array>();
  REQUIRE(cols.size() == 2);
  REQUIRE(cols[0].get<Object>().at("readable").get<bool>());
  REQUIRE(cols[0].get<Object>().at("editable").get<bool>());
  REQUIRE(!cols[1].get<Object>().at("readable").get<bool>());
  REQUIRE(!cols[1].get<Object>().at("editable").get<bool>());

  const auto win =
      call("rows", {Value{int64_t{1}}, Value{int64_t{2}}}).get<Object>();
  REQUIRE(adapter->batchCalls == 1);
  REQUIRE(win.at("total").get<int64_t>() == 3);
  const auto rows = win.at("rows").get<Array>();
  REQUIRE(rows.size() == 2);
  REQUIRE(rows[0].get<Array>()[0].get<double>() == 2.5);
  REQUIRE(std::get<StringPtr>(rows[0].get<Array>()[1]) == nullptr);

  {
    ActionContext ctx{node};
    const std::vector<Value> args{Value{int64_t{1}}, Value{"mass"}, Value{9.0}};
    exports.invoke(exports.find(node, "set"), ctx, args);
  }
  REQUIRE(adapter->values[1] == 9.0);
  REQUIRE(recorded.size() == 1);
  REQUIRE(recorded[0].before.get<double>() == 2.5);
  REQUIRE(recorded[0].after.get<double>() == 9.0);
  REQUIRE(throws([&] {
    ActionContext ctx{node};
    const std::vector<Value> args{Value{int64_t{0}}, Value{"opaque"},
                                  Value{1.0}};
    exports.invoke(exports.find(node, "set"), ctx, args);
  }));

  ActionContext viewCtx{node};
  exports.invoke(exports.find(node, "view"), viewCtx);
  REQUIRE(std::get<ActionView>(viewCtx.output().front()).as<Table>().rows() ==
          3);

  std::vector<std::byte> binOut{std::byte{1}};
  uint64_t stamp = 42;
  REQUIRE(!adapter->readBinaryWindow(0, 2, binOut, stamp));
  REQUIRE(binOut.empty());
  REQUIRE(stamp == 42);

  mutations.unobserve(token);
}

TEST(Table_ColumnUnitsAndStamp, RuntimeFixture,
     "Table::columnUnit и Table::stamp должны иметь дефолты на базовом "
     "контракте, поддерживаться в BasicTable и отдаваться через "
     "exportTable::columns.") {
  struct MinimalTable final : Table {
    double v = 0.0;
    size_t rows() const noexcept override { return 1; }
    size_t columns() const noexcept override { return 1; }
    ColumnView column(size_t index) const override {
      if (index != 0)
        throw Exception<MinimalTable>("out of range");
      return {"value", tableType<double>(), &v, 1, sizeof(double)};
    }
    void resize(size_t) override {}

  protected:
    void *mutableElement(size_t, size_t) override { return &v; }
  };

  MinimalTable minimal;
  const Table &minimalView = minimal;
  REQUIRE(minimalView.columnUnit(0).empty());
  REQUIRE(minimalView.stamp() == 0);

  auto root = fixture.build(fixture.root);
  auto built = root.emplace<BasicTable, Table>("metrics");
  exportTable(built);

  const uint64_t initialStamp = built->stamp();
  REQUIRE(initialStamp != 0);

  built->addColumn<double>("time", "ms");
  const uint64_t afterTimeCol = built->stamp();
  REQUIRE(afterTimeCol != initialStamp);
  REQUIRE(built->columnUnit(0) == "ms");

  built->addColumn<double>("ratio");
  const uint64_t afterRatioCol = built->stamp();
  REQUIRE(afterRatioCol != afterTimeCol);
  REQUIRE(built->columnUnit(1).empty());

  built->setColumnUnit(1, "%");
  const uint64_t afterUnitIndex = built->stamp();
  REQUIRE(afterUnitIndex != afterRatioCol);
  REQUIRE(built->columnUnit(1) == "%");

  built->setColumnUnit("time", "us");
  const uint64_t afterUnitName = built->stamp();
  REQUIRE(afterUnitName != afterUnitIndex);
  REQUIRE(built->columnUnit(0) == "us");

  REQUIRE(throws([&] { (void)built->columnUnit(2); }));
  REQUIRE(throws([&] { built->setColumnUnit(2, "s"); }));
  REQUIRE(throws([&] { built->setColumnUnit("missing", "s"); }));

  built->resize(1);
  const uint64_t afterResize = built->stamp();
  REQUIRE(afterResize != afterUnitName);

  static_cast<Table &>(*built).addRow(1.5, 50.0);
  const uint64_t afterAddRow = built->stamp();
  REQUIRE(afterAddRow != afterResize);

  built->set(1, 1, Value{75.0});
  const uint64_t afterSet = built->stamp();
  REQUIRE(afterSet != afterAddRow);

  auto span = built->values<double>("time");
  const uint64_t afterValues = built->stamp();
  REQUIRE(afterValues != afterSet);
  span[0] = 2.0;

  built->setColumnUnit(1, "");
  auto &exports = fixture.run_ctx.nodes.exports;
  ActionContext ctx{built.id()};
  exports.invoke(exports.find(built.id(), "columns"), ctx, {});
  const auto cols = std::get<Value>(ctx.output().front()).get<Array>();
  REQUIRE(cols.size() == 2);
  const auto &col0 = cols[0].get<Object>();
  const auto &col1 = cols[1].get<Object>();
  REQUIRE(col0.at("name").get<std::string>() == "time");
  REQUIRE(col0.at("unit").get<std::string>() == "us");
  REQUIRE(col1.at("name").get<std::string>() == "ratio");
  REQUIRE(!col1.contains("unit"));
}

} // namespace Lattice
