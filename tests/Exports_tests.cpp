#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>
#include <lattice-tools/Color.hpp>
#include <lattice-tools/TextFormatter.hpp>

#include <Lattice/Lattice.hpp>

namespace Lattice {

TEST(Exports_ActionContextAndTypedArguments, RuntimeFixture,
     "Action должен получать типизированные аргументы и иметь возможность "
     "изменить контекст вызова.") {
  const NodeId child =
      fixture.run_ctx.nodes.factory.folder(fixture.root, "child");
  std::string received;

  const ExportId action =
      fixture.build(fixture.root)
          .action<std::string>("navigate",
                               [&](ActionContext &context, std::string path) {
                                 received = std::move(path);
                                 context.setNode(child);
                                 context.emit(Value{"done"});
                               },
                               {"path"});

  ResolvedExport resolved = fixture.run_ctx.nodes.exports.resolve(action);
  REQUIRE(resolved.invoke != nullptr);
  REQUIRE(resolved.argumentTypes.size() == 1);
  REQUIRE(resolved.argumentNames.size() == 1 &&
          resolved.argumentNames[0] == "path");
  REQUIRE(resolved.requiredArguments == 1);
  REQUIRE(resolved.argumentTypes.front().is<std::string>());

  ActionContext context{fixture.root};
  const std::vector<Value> arguments{Value{"child"}};
  resolved.invoke(resolved.object, context, arguments);

  REQUIRE(received == "child");
  REQUIRE(context.node() == child);
  REQUIRE(context.output().size() == 1);
  REQUIRE(std::get<Value>(context.output().front()).get<std::string>() ==
          "done");
}

TEST(Exports_OptionalTrailingActionArgument, RuntimeFixture,
     "Optional аргумент действия должен принимать как значение, так и его "
     "отсутствие.") {
  std::optional<std::string> received;
  const ExportId action = fixture.build(fixture.root)
                              .action<std::optional<std::string>>(
                                  "run",
                                  [&](std::optional<std::string> name) {
                                    received = std::move(name);
                                  },
                                  {"name"});

  ResolvedExport resolved = fixture.run_ctx.nodes.exports.resolve(action);
  REQUIRE(resolved.argumentTypes.size() == 1);
  REQUIRE(resolved.requiredArguments == 0);
  REQUIRE(resolved.argumentTypes.front().is<std::string>());

  ActionContext context{fixture.root};
  resolved.invoke(resolved.object, context, {});
  REQUIRE(!received);

  const std::vector<Value> arguments{Value{"case"}};
  resolved.invoke(resolved.object, context, arguments);
  REQUIRE(received == "case");
}

TEST(Exports_ActionContextStructuredView, RuntimeFixture,
     "ActionContext должен возвращать non-owning типизированное "
     "представление.") {
  struct View {
    int value = 0;
  } view{42};

  const ExportId action =
      fixture.build(fixture.root).action("view", [&](ActionContext &context) {
        context.present(view);
      });

  ActionContext context{fixture.root};
  fixture.run_ctx.nodes.exports.invoke(action, context);

  REQUIRE(context.output().size() == 1);
  const auto &output = std::get<ActionView>(context.output().front());
  REQUIRE(output.is<View>());
  REQUIRE(output.as<View>().value == 42);
}

TEST(Exports_LegacyActionCallback, RuntimeFixture,
     "Action без аргументов должен продолжать принимать обычный callback "
     "void().") {
  bool invoked = false;
  const ExportId action =
      fixture.build(fixture.root).action("legacy", [&] { invoked = true; });

  fixture.run_ctx.nodes.exports.invoke(action);
  REQUIRE(invoked);
}

TEST(Exports_LocalScopeIsCreatedLazily, RuntimeFixture,
     "Первый локальный export должен создать scope владельца и быть виден "
     "только из его ветки.") {
  auto &nodes = fixture.run_ctx.nodes;
  const NodeId branch = nodes.factory.folder(fixture.root, "branch");
  bool invoked = false;

  REQUIRE(nodes.context.findScope(branch) == InvalidContextScopeId);
  fixture.build(branch).action("local", [&] { invoked = true; });

  const ContextScopeId scope = nodes.context.findScope(branch);
  REQUIRE(scope != InvalidContextScopeId);

  ExportsView exports = fixture.build(branch).exports();
  const RoleId role = exports.role("local");
  REQUIRE(!exports.resolve(role, fixture.root));

  ResolvedExport local = exports.resolve(role, branch);
  REQUIRE(local.invoke != nullptr);
  ActionContext context{branch};
  local.invoke(local.object, context, {});
  REQUIRE(invoked);
}

TEST(Exports_GlobalDoesNotCreateOwnerScope, RuntimeFixture,
     "Глобальный export должен быть доступен из любой ветки без создания scope "
     "владельца.") {
  auto &nodes = fixture.run_ctx.nodes;
  const NodeId owner = nodes.factory.folder(fixture.root, "owner");
  const NodeId branch = nodes.factory.folder(fixture.root, "branch");
  bool invoked = false;

  fixture.build(owner).globalAction("global", [&] { invoked = true; });
  REQUIRE(nodes.context.findScope(owner) == InvalidContextScopeId);

  ExportsView exports = fixture.build(branch).exports();
  const RoleId role = exports.role("global");
  ResolvedExport global = exports.resolve(role, branch);
  REQUIRE(global.invoke != nullptr);

  const auto visible = exports.available(branch);
  auto visibleIt = visible.begin();
  REQUIRE(visibleIt != visible.end());
  REQUIRE(exports.name(*visibleIt) == "global");
  REQUIRE(visibleIt->global);
  REQUIRE(visibleIt->state == ContextResolutionState::Resolved);
  ++visibleIt;
  REQUIRE(visibleIt == visible.end());

  ActionContext context{branch};
  global.invoke(global.object, context, {});
  REQUIRE(invoked);
}

TEST(Exports_LocalShadowsGlobal, RuntimeFixture,
     "Локальный export с тем же именем должен перекрывать глобальный внутри "
     "своей ветки.") {
  auto &nodes = fixture.run_ctx.nodes;
  const NodeId globalOwner = nodes.factory.folder(fixture.root, "global-owner");
  const NodeId branch = nodes.factory.folder(fixture.root, "branch");
  int selected = 0;

  const ExportId globalId =
      fixture.build(globalOwner).globalAction("select", [&] { selected = 1; });
  const ExportId localId =
      fixture.build(branch).action("select", [&] { selected = 2; });

  ExportsView exports = fixture.build(branch).exports();
  const RoleId role = exports.role("select");

  ActionContext rootContext{fixture.root};
  ResolvedExport global = exports.resolve(role, fixture.root);
  global.invoke(global.object, rootContext, {});
  REQUIRE(selected == 1);

  ActionContext branchContext{branch};
  ResolvedExport local = exports.resolve(role, branch);
  local.invoke(local.object, branchContext, {});
  REQUIRE(selected == 2);

  REQUIRE(exports.resolveExport(localId, branch));
  REQUIRE(!exports.resolveExport(globalId, branch));
  REQUIRE(exports.resolveExport(globalId, fixture.root));

  const auto visible = exports.available(branch);
  auto visibleIt = visible.begin();
  REQUIRE(visibleIt != visible.end());
  REQUIRE(visibleIt->owner == branch);
  REQUIRE(!visibleIt->global);
  ++visibleIt;
  REQUIRE(visibleIt == visible.end());
}

TEST(Exports_GlobalAliasSharesExport, RuntimeFixture,
     "Alias должен разрешаться в тот же export без дублирования action.") {
  auto &nodes = fixture.run_ctx.nodes;
  const NodeId owner = nodes.factory.folder(fixture.root, "owner");
  const NodeId branch = nodes.factory.folder(fixture.root, "branch");
  int invoked = 0;

  auto build = fixture.build(owner);
  const ExportId target = build.globalAction("quit", [&] { ++invoked; });
  build.globalAlias("exit", target);

  ExportsView exports = fixture.build(branch).exports();
  ResolvedExport quit = exports.resolve(exports.role("quit"), branch);
  ResolvedExport exit = exports.resolve(exports.role("exit"), branch);

  REQUIRE(quit);
  REQUIRE(exit);
  REQUIRE(exports.resolveExport(target, branch));
  REQUIRE(exports.name(target) == "quit");

  ActionContext context{branch};
  quit.invoke(quit.object, context, {});
  exit.invoke(exit.object, context, {});
  REQUIRE(invoked == 2);
}

TEST(Exports_ExplicitEditsAndRawWrites, RuntimeFixture) {
  auto &exports = fixture.run_ctx.nodes.exports;
  int value = 1;
  const auto id = fixture.build(fixture.root).param("edit", value);
  std::vector<ParamChange> changes;
  const auto observer =
      exports.observeParameters([&](ExportId changed, ParamChange change) {
        REQUIRE(changed == id);
        changes.push_back(change);
      });
  auto resolved = exports.resolve(id);
  REQUIRE(resolved.set(resolved.object, Value{int64_t(2)}));
  REQUIRE(changes.empty());
  const auto refused = exports.set(id, Value{"invalid"});
  REQUIRE(!refused && refused.rejection().code == ParamError::Type);
  REQUIRE(value == 2 && changes.empty());
  REQUIRE(exports.set(id, Value{int64_t(3)}));
  REQUIRE(value == 3);
  REQUIRE(changes.size() == 1 && changes.back() == ParamChange::Set);
  exports.reset(id);
  REQUIRE(value == 3 && changes.back() == ParamChange::Reset);
  exports.remove(fixture.root);
  REQUIRE(changes.back() == ParamChange::Remove);
  exports.unobserveParameters(observer);
  const auto other = fixture.build(fixture.root).param("other", value);
  REQUIRE(exports.set(other, Value{int64_t(4)}));
  REQUIRE(changes.size() == 3);
}

TEST(Exports_UnobserveWhileNotifying, RuntimeFixture,
     "Наблюдатель может снять себя и другого во время уведомления; добавленный "
     "ждёт следующего.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  int value = 0;
  const auto id = fixture.build(fixture.root).param("value", value);
  int first = 0, second = 0, late = 0;
  uint64_t firstToken = 0, secondToken = 0, lateToken = 0;
  firstToken = exports.observeParameters([&](ExportId, ParamChange) {
    ++first;
    exports.unobserveParameters(firstToken);
    exports.unobserveParameters(secondToken);
    lateToken =
        exports.observeParameters([&](ExportId, ParamChange) { ++late; });
  });
  secondToken =
      exports.observeParameters([&](ExportId, ParamChange) { ++second; });

  REQUIRE(exports.set(id, int64_t(1)));
  REQUIRE(first == 1 && second == 0 && late == 0);
  REQUIRE(exports.set(id, int64_t(2)));
  REQUIRE(first == 1 && second == 0 && late == 1);
  exports.unobserveParameters(lateToken);
}

TEST(Exports_OverrideValueNotifiesOverrideAndFollows, RuntimeFixture,
     "overrideValue меняет значение, толкает последователей и уведомляет "
     "ParamChange::Override без Set.") {
  auto &exports = fixture.run_ctx.nodes.exports;
  int64_t source = 1;
  int64_t follower = 0;
  const auto sourceId = fixture.build(fixture.root).param("source", source);
  const auto followerId =
      fixture.build(fixture.root).param("follower", follower);
  REQUIRE(exports.link(followerId, sourceId, "source"));

  std::vector<std::pair<ExportId, ParamChange>> changes;
  const auto token =
      exports.observeParameters([&](ExportId changed, ParamChange change) {
        changes.emplace_back(changed, change);
      });

  REQUIRE(exports.overrideValue(sourceId, Value{int64_t(42)}));
  REQUIRE(source == 42);
  REQUIRE(follower == 42);
  REQUIRE((changes == std::vector<std::pair<ExportId, ParamChange>>{
                          {sourceId, ParamChange::Override},
                          {followerId, ParamChange::Follow},
                      }));

  changes.clear();
  REQUIRE(exports.overrideValue(followerId, Value{int64_t(7)}));
  REQUIRE(follower == 7);
  REQUIRE(!exports.link(followerId));
  REQUIRE((changes == std::vector<std::pair<ExportId, ParamChange>>{
                          {followerId, ParamChange::Override},
                      }));

  exports.unobserveParameters(token);
}

TEST(Color_RgbParameterCodec, RuntimeFixture,
     "Rgb should be read as #rrggbb, keep floats after a set and refuse text "
     "that is no color.") {
  Rgb color = Rgb::hex(0xf2f2f5);
  const ExportId id = fixture.build(fixture.root).param("color", color);

  REQUIRE(fixture.run_ctx.nodes.exports.value(id).get<std::string>() ==
          "#f2f2f5");
  REQUIRE(fixture.run_ctx.nodes.exports.set(id, Value{"#FF8000"}));
  REQUIRE(color.r == 1.0f);
  REQUIRE(color.g == 128.0f / 255.0f);
  REQUIRE(color.b == 0.0f);
  REQUIRE(!fixture.run_ctx.nodes.exports.set(id, Value{"#ff8000 bold"}));
  REQUIRE(!fixture.run_ctx.nodes.exports.set(id, Value{glm::vec3{1.0f}}));
  REQUIRE(color.hex() == 0xff8000u);
}

TEST(TextFormatter_StyleParameterCodec, RuntimeFixture,
     "TextStyle should remain an ordinary parameter through ParamAdapter.") {
  TextStyle style = TextStyle::Bold | TextStyle::rgb(0x7aa2f7);
  const ExportId id = fixture.build(fixture.root).param("style", style);

  REQUIRE(fixture.run_ctx.nodes.exports.value(id).get<std::string>() ==
          "#7aa2f7 bold");
  REQUIRE(fixture.run_ctx.nodes.exports.set(id, Value{"#f7768e dim"}));
  REQUIRE(style == (TextStyle::Dim | TextStyle::rgb(0xf7768e)));
}

} // namespace Lattice
