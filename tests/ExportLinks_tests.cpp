#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

#include <Lattice/Lattice.hpp>

namespace Lattice {

namespace {

struct Palette {
    std::string bg = "#1b1b1f";
    std::string scene = "#000000";
    std::string panel = "#111111";
    double size = 1.0;
};

struct Calls {
    int reloads = 0;
    int rebuilds = 0;
    void reload() { ++reloads; }
    void rebuild() { ++rebuilds; }
    void resize(double) {}
};

}

TEST(ExportLinks_FollowAndOwnValue, RuntimeFixture,
    "Параметр-ссылка берёт значение цели и её записи; своё значение снимает ссылку, `&имя` ставит снова.") {
    Palette palette;
    auto root = fixture.build(fixture.root);
    const ExportId bg = root.param("bg", palette.bg);
    const ExportId scene = root.param("scene", palette.scene);
    auto& exports = fixture.run_ctx.nodes.exports;
    ExportsView view{fixture.run_ctx.nodes};

    std::vector<std::pair<ExportId, ParamChange>> changes;
    const auto token = exports.observeParameters([&](ExportId id, ParamChange change) { changes.emplace_back(id, change); });

    REQUIRE(view.set(exports.resolve(scene), Value{"&bg"}));
    REQUIRE(palette.scene == "#1b1b1f");
    REQUIRE(view.link(scene) && view.link(scene)->target == bg && view.link(scene)->name == "bg");
    REQUIRE((changes.back() == std::pair{scene, ParamChange::Link}));

    REQUIRE(exports.set(bg, Value{"#2e3440"}));
    REQUIRE(palette.scene == "#2e3440");
    REQUIRE((changes.back() == std::pair{scene, ParamChange::Follow}));

    REQUIRE(exports.set(scene, Value{"#3b4252"}));
    REQUIRE(!view.link(scene));
    REQUIRE(exports.set(bg, Value{"#000001"}));
    REQUIRE(palette.scene == "#3b4252");
    REQUIRE(!exports.get(bg)->linked);

    REQUIRE(view.set(exports.resolve(scene), Value{"\\&literal"}));
    REQUIRE(palette.scene == "&literal");
    exports.unobserveParameters(token);
}

TEST(ExportLinks_ChainAndLoop, RuntimeFixture,
    "Цепочка ссылок проталкивает значение по порядку; ссылка, замыкающая круг, — отказ.") {
    Palette palette;
    auto root = fixture.build(fixture.root);
    const ExportId bg = root.param("bg", palette.bg);
    const ExportId scene = root.param("scene", palette.scene);
    const ExportId panel = root.param("panel", palette.panel);
    auto& exports = fixture.run_ctx.nodes.exports;

    REQUIRE(exports.link(scene, bg));
    REQUIRE(exports.link(panel, scene));
    REQUIRE(palette.panel == "#1b1b1f");
    REQUIRE(exports.set(bg, Value{"#abcdef"}));
    REQUIRE(palette.scene == "#abcdef" && palette.panel == "#abcdef");

    const auto loop = exports.link(bg, panel);
    REQUIRE(!loop && loop.rejection().code == ParamError::Link);
    REQUIRE(!exports.link(bg, bg));
}

TEST(ExportLinks_RefusedKindTypeAndName, RuntimeFixture,
    "Ссылка на экспорт другого типа, другого вида или неизвестное имя — отказ, значение не меняется.") {
    Palette palette;
    Calls calls;
    auto root = fixture.build(fixture.root);
    const ExportId bg = root.param("bg", palette.bg);
    const ExportId size = root.param("size", palette.size);
    const ExportId reload = root.action("reload", [&] { calls.reload(); });
    const ExportId resize = root.action<double>("resize", [&](double x) { calls.resize(x); }, {"x"});
    auto& exports = fixture.run_ctx.nodes.exports;
    ExportsView view{fixture.run_ctx.nodes};

    REQUIRE(!exports.link(size, bg));
    REQUIRE(palette.size == 1.0);
    REQUIRE(!exports.link(bg, reload));
    REQUIRE(!exports.link(reload, resize));
    const auto unknown = view.link(bg, "nothing");
    REQUIRE(!unknown && unknown.rejection().code == ParamError::Link);
}

TEST(ExportLinks_ActionForwards, RuntimeFixture,
    "Действие-ссылка переадресует вызов цели; снятие ссылки возвращает своё действие.") {
    Calls calls;
    auto root = fixture.build(fixture.root);
    auto graphics = root.branch("Graphics");
    auto main = graphics.branch("main");
    const ExportId rebuild = main.action("rebuild", [&] { calls.rebuild(); });
    const ExportId reload = root.action("reload", [&] { calls.reload(); });
    auto& exports = fixture.run_ctx.nodes.exports;
    ExportsView view{fixture.run_ctx.nodes};

    REQUIRE(view.link(reload, "/Graphics/main/rebuild"));
    exports.invoke(reload);
    REQUIRE(calls.rebuilds == 1 && calls.reloads == 0);
    const ResolvedExport resolved = exports.resolve(reload);
    ActionContext context;
    resolved.invoke(resolved.object, context, {});
    REQUIRE(calls.rebuilds == 2);

    exports.unlink(reload);
    exports.invoke(reload);
    REQUIRE(calls.rebuilds == 2 && calls.reloads == 1);
    REQUIRE(!exports.get(rebuild)->linked);
}

TEST(ExportLinks_BrokenKeepsValue, RuntimeFixture,
    "Цель ушла с веткой: ссылка остаётся оборванной, значение — последним; своя запись её снимает.") {
    Palette source;
    Palette palette;
    auto root = fixture.build(fixture.root);
    auto theme = root.branch("Theme");
    theme.param("bg", source.bg);
    const ExportId scene = root.param("scene", palette.scene);
    auto& exports = fixture.run_ctx.nodes.exports;
    ExportsView view{fixture.run_ctx.nodes};

    REQUIRE(view.link(scene, "/Theme/bg"));
    REQUIRE(palette.scene == "#1b1b1f");
    exports.remove(theme.id());
    REQUIRE(view.link(scene) && view.link(scene)->target == InvalidExportId && view.link(scene)->name == "/Theme/bg");
    REQUIRE(palette.scene == "#1b1b1f");
    REQUIRE(exports.set(scene, Value{"#222222"}));
    REQUIRE(!view.link(scene));
}

TEST(ExportLinks_FollowsByDeclaration, RuntimeFixture,
    "follows в композиции ставит ссылку по умолчанию без события для наблюдателей.") {
    Palette palette;
    auto root = fixture.build(fixture.root);
    const ExportId bg = root.param("bg", palette.bg);
    auto& exports = fixture.run_ctx.nodes.exports;
    int heard = 0;
    const auto token = exports.observeParameters([&](ExportId, ParamChange) { ++heard; });

    const ExportId scene = root.param("scene", palette.scene).follows("bg");
    REQUIRE(heard == 0 && palette.scene == "#1b1b1f");
    REQUIRE(exports.link(scene)->target == bg);
    exports.unobserveParameters(token);
}

TEST(ExportLinks_AmbiguousName, RuntimeFixture,
    "Имя, которое Context видит у двух узлов, — отказ со списком путей кандидатов.") {
    Palette first;
    Palette second;
    Palette palette;
    auto root = fixture.build(fixture.root);
    auto light = root.branch("light");
    auto dark = root.branch("dark");
    light.globalParam("bg", first.bg);
    dark.globalParam("bg", second.bg);
    const ExportId scene = root.param("scene", palette.scene);
    ExportsView view{fixture.run_ctx.nodes};

    const auto refused = view.link(scene, "bg");
    REQUIRE(!refused && refused.rejection().code == ParamError::Link);
    REQUIRE((refused.rejection().expected == std::vector<std::string>{"/light/bg", "/dark/bg"}));
}

}

namespace Lattice {

namespace {
void composeLook(NodeBuild root) {
    auto palette = root.emplace<Palette>("palette");
    palette.param("bg", palette->bg);
}
}

TEST(ExportLinks_PathAsTreeShowsIt, RuntimeFixture,
    "Путь ссылки принимает сегменты, как их показывает дерево: тип безымянного корня пакета и `Тип:имя`.") {
    auto& nodes = fixture.run_ctx.nodes;
    const auto type = fixture.run_ctx.blueprints.addComposition("Look", composeLook);
    const auto look = nodes.builder.add(fixture.root, type);
    REQUIRE(nodes.registry.require(look).name.empty());
    Palette palette;
    const ExportId scene = fixture.build(fixture.root).param("scene", palette.scene);
    ExportsView view{nodes};

    REQUIRE(view.link(scene, "/Look/palette/bg"));
    REQUIRE(palette.scene == "#1b1b1f");
    REQUIRE(view.link(scene, "/Look/Palette:palette/bg"));
    REQUIRE(!view.link(scene, "/Other/palette/bg"));
    nodes.ops.destroyBranch(look);
}

}
