#include <algorithm>
#include <string>
#include <vector>

#include <Lattice/Composition.hpp>
#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

namespace Lattice {

TEST(FileExports_FileVariantsSelfExportsAndNotifiesPath, RuntimeFixture,
     "exportFileVariants публикует selected с choices и read-only path, "
     "уведомляя наблюдателей path при переключении.") {
  std::vector<std::string> delivered;
  auto style = fixture.build(fixture.root)
                   .emplace<FileVariants>(
                       "style", std::vector<std::string>{".css"},
                       [&](const std::filesystem::path &file) -> ParamResult {
                         if (file.filename() == "broken.css")
                           return reject(ParamError::Invalid, "broken css");
                         delivered.push_back(file.generic_string());
                         return {};
                       });
  exportFileVariants(style);
  style->setSources({{"broken", "/cfg/broken.css"},
                     {"compact", "/cfg/compact.css"},
                     {"standard", "/cfg/standard.css"}});
  style->setDefault("standard");

  auto &exports = fixture.run_ctx.nodes.exports;
  const ExportId selectedId = exports.find(style.id(), "selected");
  const ExportId pathId = exports.find(style.id(), "path");
  REQUIRE(selectedId != InvalidExportId);
  REQUIRE(pathId != InvalidExportId);
  REQUIRE(exports.rules(pathId).locked);
  REQUIRE(exports.value<std::string>(selectedId) == "standard");
  REQUIRE(exports.value<std::string>(pathId).empty());

  std::vector<std::pair<ExportId, ParamChange>> observed;
  const auto token =
      exports.observeParameters([&](ExportId id, ParamChange change) {
        observed.emplace_back(id, change);
      });

  const auto rejected = exports.set(selectedId, std::string("broken"));
  REQUIRE(!rejected);
  REQUIRE(rejected.rejection().message == "broken css");
  REQUIRE(exports.value<std::string>(selectedId) == "standard");
  REQUIRE(observed.empty());

  REQUIRE(exports.set(selectedId, std::string("compact")));
  REQUIRE(exports.value<std::string>(selectedId) == "compact");
  REQUIRE(exports.value<std::string>(pathId) == "/cfg/compact.css");
  REQUIRE((delivered == std::vector<std::string>{"/cfg/compact.css"}));
  REQUIRE((observed ==
           std::vector<std::pair<ExportId, ParamChange>>{
               {pathId, ParamChange::Follow}, {selectedId, ParamChange::Set}}));
  exports.unobserveParameters(token);
}

TEST(FileExports_FileSetSynchronizesTogglesAndPaths, RuntimeFixture,
     "exportFileSet синхронизирует bool-экспорты при смене источников и "
     "уведомляет paths при переключении и удалении активных файлов.") {
  std::vector<std::pair<std::string, bool>> events;
  auto snippets = fixture.build(fixture.root)
                      .emplace<FileSet>(
                          "snippets", std::vector<std::string>{".css"},
                          [&](const std::filesystem::path &file,
                              bool enabled) -> ParamResult {
                            if (file.filename() == "bad.css")
                              return reject(ParamError::Invalid, "rejected");
                            events.emplace_back(file.generic_string(), enabled);
                            return {};
                          });
  exportFileSet(snippets);

  auto &exports = fixture.run_ctx.nodes.exports;
  const ExportId pathsId = exports.find(snippets.id(), "paths");
  REQUIRE(pathsId != InvalidExportId);
  REQUIRE(exports.rules(pathsId).locked);
  REQUIRE(exports.value(pathsId).require<Array>().empty());

  snippets->setSources({{"alpha", "/cfg/alpha.css"},
                        {"bad", "/cfg/bad.css"},
                        {"beta", "/cfg/beta.css"}});
  const ExportId alphaId = exports.find(snippets.id(), "alpha");
  const ExportId badId = exports.find(snippets.id(), "bad");
  const ExportId betaId = exports.find(snippets.id(), "beta");
  REQUIRE(alphaId != InvalidExportId);
  REQUIRE(badId != InvalidExportId);
  REQUIRE(betaId != InvalidExportId);

  std::vector<std::pair<ExportId, ParamChange>> observed;
  const auto token =
      exports.observeParameters([&](ExportId id, ParamChange change) {
        observed.emplace_back(id, change);
      });

  REQUIRE(!exports.set(badId, true));
  REQUIRE(exports.value<bool>(badId) == false);
  REQUIRE(exports.set(alphaId, true));
  REQUIRE(exports.set(betaId, true));

  const auto paths = exports.value(pathsId).require<Array>();
  REQUIRE(paths.size() == 2);
  CHECK(paths[0].get<std::string>() == "/cfg/alpha.css");
  CHECK(paths[1].get<std::string>() == "/cfg/beta.css");
  REQUIRE((observed == std::vector<std::pair<ExportId, ParamChange>>{
                           {pathsId, ParamChange::Follow},
                           {alphaId, ParamChange::Set},
                           {pathsId, ParamChange::Follow},
                           {betaId, ParamChange::Set}}));

  observed.clear();
  snippets->setSources(
      {{"alpha", "/cfg/alpha.css"}, {"gamma", "/cfg/gamma.css"}});
  CHECK(exports.find(snippets.id(), "alpha") == alphaId);
  CHECK(exports.find(snippets.id(), "bad") == InvalidExportId);
  CHECK(exports.find(snippets.id(), "beta") == InvalidExportId);
  CHECK(exports.find(snippets.id(), "gamma") != InvalidExportId);
  CHECK(exports.value<bool>(alphaId) == true);
  const auto updatedPaths = exports.value(pathsId).require<Array>();
  REQUIRE(updatedPaths.size() == 1);
  CHECK(updatedPaths[0].get<std::string>() == "/cfg/alpha.css");
  REQUIRE(std::ranges::any_of(observed, [&](const auto &e) {
    return e.first == betaId && e.second == ParamChange::Remove;
  }));
  REQUIRE(std::ranges::any_of(observed, [&](const auto &e) {
    return e.first == pathsId && e.second == ParamChange::Follow;
  }));

  exports.unobserveParameters(token);
}

TEST(FileExports_FileSetAutoIndexAndSyncEnabled, RuntimeFixture,
     "FileSet создаёт записи выключенными по умолчанию, поддерживает autoIndex "
     "и "
     "syncEnabled без вызова receiver.") {
  int receiverCalls = 0;
  auto plugins = fixture.build(fixture.root)
                     .emplace<FileSet>(
                         "plugins", std::vector<std::string>{".so"},
                         [&](const std::filesystem::path &, bool) {
                           ++receiverCalls;
                           return ParamResult{};
                         },
                         /*autoIndex=*/false);
  exportFileSet(plugins);
  REQUIRE(!plugins->autoIndex);
  plugins->setSources({{"Alpha", "/pkg/libAlpha.so"}});

  auto &exports = fixture.run_ctx.nodes.exports;
  const ExportId alphaId = exports.find(plugins.id(), "Alpha");
  REQUIRE(alphaId != InvalidExportId);
  REQUIRE(exports.value<bool>(alphaId) == false);
  REQUIRE(exports.value(exports.find(plugins.id(), "paths"))
              .require<Array>()
              .empty());
  REQUIRE(receiverCalls == 0);

  std::vector<std::pair<ExportId, ParamChange>> observed;
  const auto token =
      exports.observeParameters([&](ExportId id, ParamChange change) {
        observed.emplace_back(id, change);
      });

  plugins->syncEnabled("Alpha", true);
  REQUIRE(receiverCalls == 0);
  REQUIRE(exports.value<bool>(alphaId) == true);
  REQUIRE(exports.value(exports.find(plugins.id(), "paths"))
              .require<Array>()
              .size() == 1);
  REQUIRE(std::ranges::any_of(observed, [&](const auto &e) {
    return e.first == alphaId && e.second == ParamChange::Follow;
  }));

  plugins->syncEnabled("Alpha", false);
  REQUIRE(receiverCalls == 0);
  REQUIRE(exports.value<bool>(alphaId) == false);
  REQUIRE(exports.value(exports.find(plugins.id(), "paths"))
              .require<Array>()
              .empty());

  // Removing an enabled entry via setSources must drop its export before
  // invoking receiver(_, false), with no dangling reads.
  plugins->syncEnabled("Alpha", true);
  std::optional<bool> observedAlphaDuringRemove;
  NodeId set2Id = InvalidNodeId;
  auto set2 = fixture.build(fixture.root)
                  .emplace<FileSet>(
                      "plugins2", std::vector<std::string>{".so"},
                      [&](const std::filesystem::path &, bool enabled) {
                        if (!enabled)
                          observedAlphaDuringRemove =
                              exports.find(set2Id, "One") != InvalidExportId;
                        return ParamResult{};
                      });
  set2Id = set2.id();
  exportFileSet(set2);
  set2->setSources({{"One", "/pkg/libOne.so"}});
  const ExportId oneId = exports.find(set2.id(), "One");
  REQUIRE(exports.set(oneId, true));
  set2->setSources({});
  REQUIRE(exports.find(set2.id(), "One") == InvalidExportId);
  REQUIRE(observedAlphaDuringRemove.has_value());
  REQUIRE(*observedAlphaDuringRemove == false);
  exports.unobserveParameters(token);
}

} // namespace Lattice
