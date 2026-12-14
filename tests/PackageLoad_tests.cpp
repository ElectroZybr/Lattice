#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>

#include <Lattice/Lattice.hpp>
#include <Lattice/kernel/PackageHost.hpp>
#include <Lattice/kernel/Runtime.hpp>
#include <Lattice/tests/TestPackages/SlotImpl/SlotAPI.hpp>
#include <lattice-messages/Messages.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace Lattice {

TEST(Package_Empty, RuntimeFixture,
     "Пустой пакет должен успешно загрузиться.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Empty");

  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  auto *package = fixture.packageManager.findCandidate("Empty");

  REQUIRE(package);
  REQUIRE(package->status == LoadStatus::Loaded);
}

TEST(Package_MissingDependency, RuntimeFixture,
     "Пакет с отсутствующей зависимостью не должен попасть в очередь "
     "загрузки.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/MissingDependency");

  fixture.packageManager.checkCandidates();

  auto *package = fixture.packageManager.findCandidate("MissingDependency");

  REQUIRE(package);
  REQUIRE(package->status == LoadStatus::MissingDependency);
  REQUIRE(fixture.packageManager.queue().empty());
}

TEST(Package_DependencyOrder, RuntimeFixture,
     "Зависимость должна находиться в очереди загрузки раньше зависимого "
     "пакета.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Provider");

  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Consumer");

  fixture.packageManager.checkCandidates();

  const auto &queue = fixture.packageManager.queue();

  REQUIRE(queue.size() == 2);

  REQUIRE(queue[0]->manifest.id == "Provider");
  REQUIRE(queue[1]->manifest.id == "Consumer");
}

TEST(Package_DependencyCycle, RuntimeFixture,
     "Циклическая зависимость должна быть обнаружена до регистрации пакетов.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/CycleA");

  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/CycleB");

  fixture.packageManager.checkCandidates();

  auto *a = fixture.packageManager.findCandidate("CycleA");
  auto *b = fixture.packageManager.findCandidate("CycleB");

  REQUIRE(a);
  REQUIRE(b);

  REQUIRE(a->status == LoadStatus::DependencyCycle);
  REQUIRE(b->status == LoadStatus::DependencyCycle);

  REQUIRE(fixture.packageManager.queue().empty());
}

TEST(Package_Provider, RuntimeFixture,
     "Пакет, предоставляющий API или компонент, должен успешно загрузиться.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Provider");

  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  auto *package = fixture.packageManager.findCandidate("Provider");

  REQUIRE(package);
  REQUIRE(package->status == LoadStatus::Loaded);
  REQUIRE(package->library != nullptr);
}

TEST(Package_Consumer, RuntimeFixture,
     "Пакет с корректной зависимостью должен успешно загрузиться вместе с "
     "ней.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Provider");

  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Consumer");

  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  auto *provider = fixture.packageManager.findCandidate("Provider");
  auto *consumer = fixture.packageManager.findCandidate("Consumer");

  REQUIRE(provider);
  REQUIRE(consumer);

  REQUIRE(provider->status == LoadStatus::Loaded);
  REQUIRE(consumer->status == LoadStatus::Loaded);

  REQUIRE(provider->library != nullptr);
  REQUIRE(consumer->library != nullptr);
  REQUIRE(consumer->manifest.autoStart);
  REQUIRE(consumer->manifest.autoStart);
}

TEST(Package_NoCompose, RuntimeFixture,
     "Пакет без compose должен завершиться ошибкой загрузки.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/NoCompose");

  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  auto *package = fixture.packageManager.findCandidate("NoCompose");

  REQUIRE(package);
  REQUIRE(package->status == LoadStatus::Failed);
}

TEST(Package_CheckCandidatesTwice, RuntimeFixture,
     "Повторная проверка пакетов не должна дублировать очередь загрузки.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Provider");

  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Consumer");

  fixture.packageManager.checkCandidates();

  const auto firstSize = fixture.packageManager.queue().size();

  fixture.packageManager.checkCandidates();

  const auto secondSize = fixture.packageManager.queue().size();

  REQUIRE(firstSize == secondSize);
}

TEST(Package_LoadEmptyOnlyOnce, RuntimeFixture,
     "Повторная загрузка уже загруженного пакета не должна создавать вторую "
     "библиотеку.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Empty");

  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  auto *package = fixture.packageManager.findCandidate("Empty");

  REQUIRE(package);
  REQUIRE(package->status == LoadStatus::Loaded);

  auto *library = package->library;

  fixture.packageManager.loadCandidates();

  REQUIRE(package->status == LoadStatus::Loaded);
  REQUIRE(package->library == library);
}

TEST(Package_DependencyLoad, RuntimeFixture,
     "Зависимость должна быть загружена до пакета, который от неё зависит.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Provider");

  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Consumer");

  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  auto *provider = fixture.packageManager.findCandidate("Provider");
  auto *consumer = fixture.packageManager.findCandidate("Consumer");

  REQUIRE(provider);
  REQUIRE(consumer);

  REQUIRE(provider->status == LoadStatus::Loaded);
  REQUIRE(consumer->status == LoadStatus::Loaded);

  REQUIRE(provider->library != nullptr);
  REQUIRE(consumer->library != nullptr);
  REQUIRE(consumer->manifest.autoStart);
  REQUIRE(fixture.packageManager.queue()[0] == provider);
  REQUIRE(fixture.packageManager.queue()[1] == consumer);
}

TEST(Package_LibraryWithoutMetadataIsSkipped, RuntimeFixture,
     "Библиотека без lattice_package не считается пакетом.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/NoMetadata");
  REQUIRE(fixture.packageManager.findCandidate("NoMetadata") == nullptr);
}

TEST(Package_MetadataIsTyped, RuntimeFixture,
     "Метаданные пакета читаются из скомпилированного объекта.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Consumer");
  auto *consumer = fixture.packageManager.findCandidate("Consumer");
  REQUIRE(consumer);
  REQUIRE(consumer->manifest.version == (Version{1, 0, 0}));
  REQUIRE(consumer->manifest.autoStart);
  REQUIRE(Package{}.autoStart);
  REQUIRE(consumer->manifest.kernelApi == kernelApi);
  REQUIRE(consumer->manifest.dependencies.size() == 1);
  REQUIRE(consumer->manifest.dependencies[0].id == "Provider");
  REQUIRE(consumer->manifest.dependencies[0].requirement.contains(
      Version{1, 2, 0}));
  REQUIRE(!consumer->manifest.dependencies[0].requirement.contains(
      Version{0, 9, 0}));
}

namespace {

struct TempDir {
  std::filesystem::path path;

  explicit TempDir(std::string_view suffix) {
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path = std::filesystem::temp_directory_path() /
           ("lattice_pkg_test_" + std::string(suffix) + "_" +
            std::to_string(stamp));
    std::filesystem::create_directories(path);
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

void writeTextFile(const std::filesystem::path &file, std::string_view text) {
  std::filesystem::create_directories(file.parent_path());
  std::ofstream out(file);
  out << text;
}

} // namespace

TEST(Package_ManifestDataOnlyAndDisabled, RuntimeFixture,
     "Пакет с package.toml без библиотеки загружается как data-only; disabled "
     "пакет не открывает .so до enable.") {
  TempDir dir("manifest");
  writeTextFile(dir.path / "DataPack" / "package.toml",
                "id = \"DataPack\"\n"
                "name = \"Data Pack\"\n"
                "description = \"Themes and presets without native code\"\n"
                "author = \"ElectroZybr\"\n"
                "license = \"MIT\"\n"
                "homepage = \"https://latticelab.dev/datapack\"\n"
                "version = \"1.2.3\"\n"
                "enabled = true\n");

  const std::filesystem::path srcLib =
      std::filesystem::path(LATTICE_TEST_PACKAGES) / "Empty" /
      ("libTestEmpty" + std::string(DynamicLibrary::extension()));
  const std::filesystem::path disabledDir = dir.path / "DisabledEmpty";
  std::filesystem::create_directories(disabledDir);
  if (std::filesystem::is_regular_file(srcLib)) {
    std::filesystem::copy_file(srcLib, disabledDir / srcLib.filename());
    writeTextFile(disabledDir / "package.toml",
                  "id = \"Empty\"\n"
                  "name = \"Disabled Empty\"\n"
                  "version = \"1.0.0\"\n"
                  "library = \"" +
                      srcLib.filename().string() +
                      "\"\n"
                      "enabled = false\n"
                      "[dependencies]\n"
                      "DataPack = \">=1.0.0 <2.0.0\"\n");
  }

  REQUIRE(fixture.packageManager.discover(dir.path) >= 1);
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  const auto *dataPack = fixture.packageManager.findCandidate("DataPack");
  REQUIRE(dataPack != nullptr);
  REQUIRE(dataPack->status == LoadStatus::Loaded);
  REQUIRE(dataPack->library == nullptr);
  REQUIRE(dataPack->libraryPath.empty());
  REQUIRE(dataPack->manifest.version == (Version{1, 2, 3}));
  REQUIRE(dataPack->manifest.description ==
          "Themes and presets without native code");
  REQUIRE(dataPack->manifest.author == "ElectroZybr");
  REQUIRE(dataPack->manifest.license == "MIT");
  REQUIRE(dataPack->manifest.homepage == "https://latticelab.dev/datapack");

  if (std::filesystem::is_regular_file(srcLib)) {
    const auto *emptyPkg = fixture.packageManager.findCandidate("Empty");
    REQUIRE(emptyPkg != nullptr);
    REQUIRE(emptyPkg->status == LoadStatus::Disabled);
    REQUIRE(!emptyPkg->enabled);
    REQUIRE(emptyPkg->library == nullptr);

    REQUIRE(fixture.packageManager.enable("Empty"));
    REQUIRE(emptyPkg->status == LoadStatus::Loaded);
    REQUIRE(emptyPkg->library != nullptr);
    REQUIRE(fixture.run_ctx.blueprints.find("Empty") != InvalidBlueprintId);

    // Cannot unload DataPack while Empty depends on it.
    bool refused = false;
    try {
      fixture.packageManager.unload("DataPack", false);
    } catch (const ExceptionBase &) {
      refused = true;
    }
    REQUIRE(refused);

    // Cascade unload disables both Empty and DataPack (keeping the library
    // mapped by default).
    REQUIRE(fixture.packageManager.unload("DataPack", true));
    REQUIRE(emptyPkg->status == LoadStatus::Disabled);
    REQUIRE(emptyPkg->library != nullptr);
    REQUIRE(fixture.run_ctx.blueprints.find("Empty") == InvalidBlueprintId);
    REQUIRE(dataPack->status == LoadStatus::Disabled);
  }
}

TEST(Package_HotUnloadAndReloadWithBranches, RuntimeFixture,
     "Выгрузка пакета удаляет его живые ветки, снимает blueprints и закрывает "
     "библиотеку; повторное включение работает.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Provider");
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Consumer");
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  const BlueprintId providerBp = fixture.run_ctx.blueprints.find("Provider");
  const BlueprintId consumerBp = fixture.run_ctx.blueprints.find("Consumer");
  REQUIRE(providerBp != InvalidBlueprintId);
  REQUIRE(consumerBp != InvalidBlueprintId);

  const NodeId providerNode =
      fixture.run_ctx.nodes.builder.add(fixture.root, providerBp, "p1");
  const NodeId consumerNode =
      fixture.run_ctx.nodes.builder.add(fixture.root, consumerBp, "c1");
  REQUIRE(fixture.run_ctx.nodes.registry.get(providerNode) != nullptr);
  REQUIRE(fixture.run_ctx.nodes.registry.get(consumerNode) != nullptr);

  // Protected host service blocks unloading its package.
  bool hostProtected = false;
  try {
    fixture.packageManager.unload("Consumer", false, consumerNode);
  } catch (const ExceptionBase &) {
    hostProtected = true;
  }
  REQUIRE(hostProtected);
  REQUIRE(fixture.packageManager.findCandidate("Consumer")->status ==
          LoadStatus::Loaded);

  // Provider cannot unload while Consumer is active without cascade.
  bool blockedByDependent = false;
  try {
    fixture.packageManager.unload("Provider", false);
  } catch (const ExceptionBase &) {
    blockedByDependent = true;
  }
  REQUIRE(blockedByDependent);

  // Cascade unload with closeLibrary=true retires branches, drops blueprints,
  // and closes libraries.
  REQUIRE(fixture.packageManager.unload("Provider", true, InvalidNodeId, true));
  REQUIRE(fixture.run_ctx.nodes.registry.get(consumerNode) == nullptr);
  REQUIRE(fixture.run_ctx.nodes.registry.get(providerNode) == nullptr);
  REQUIRE(fixture.run_ctx.blueprints.find("Consumer") == InvalidBlueprintId);
  REQUIRE(fixture.run_ctx.blueprints.find("Provider") == InvalidBlueprintId);
  REQUIRE(fixture.packageManager.findCandidate("Consumer")->status ==
          LoadStatus::Disabled);
  REQUIRE(fixture.packageManager.findCandidate("Consumer")->library == nullptr);
  REQUIRE(fixture.packageManager.findCandidate("Provider")->status ==
          LoadStatus::Disabled);
  REQUIRE(fixture.packageManager.findCandidate("Provider")->library == nullptr);

  // Non-recursive enable of Consumer fails while Provider is disabled.
  bool blockedEnable = false;
  try {
    fixture.packageManager.enable("Consumer", false);
  } catch (const ExceptionBase &) {
    blockedEnable = true;
  }
  REQUIRE(blockedEnable);

  // Recursive enable reloads Provider then Consumer.
  REQUIRE(fixture.packageManager.enable("Consumer", true));
  REQUIRE(fixture.packageManager.findCandidate("Provider")->status ==
          LoadStatus::Loaded);
  REQUIRE(fixture.packageManager.findCandidate("Consumer")->status ==
          LoadStatus::Loaded);

  const BlueprintId reloadedConsumer =
      fixture.run_ctx.blueprints.find("Consumer");
  REQUIRE(reloadedConsumer != InvalidBlueprintId);
  const NodeId c2 =
      fixture.run_ctx.nodes.builder.add(fixture.root, reloadedConsumer, "c2");
  REQUIRE(fixture.run_ctx.nodes.registry.get(c2) != nullptr);
}

TEST(Package_SlotImplementationUnloadAndReload, RuntimeFixture,
     "Выгрузка пакета с реализацией слота очищает слот, удаляет реализацию из "
     "Blueprints и позволяет перезагрузить её.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/SlotImpl");
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  const auto *pkg = fixture.packageManager.findCandidate("SlotImpl");
  REQUIRE(pkg != nullptr);
  REQUIRE(pkg->status == LoadStatus::Loaded);
  REQUIRE(!pkg->manifest.hasComposition);
  REQUIRE(pkg->manifest.description ==
          "Provides the test Answer slot implementation");
  REQUIRE(pkg->manifest.author == "Lattice Team");
  REQUIRE(pkg->manifest.license == "GPL-3.0-only");
  REQUIRE(pkg->manifest.homepage == "https://latticelab.dev");
  REQUIRE(pkg->manifest.providedImplementations.size() == 1);

  auto rootBuild = fixture.build(fixture.root);
  auto slot = rootBuild.addSlot<LatticeTest::TestSlotAPI>("answer");
  REQUIRE(slot.select("Answer"));
  REQUIRE(slot.ref()->value() == 42);

  const BlueprintId implBp =
      fixture.run_ctx.blueprints.find("SlotImpl::Answer");
  REQUIRE(implBp != InvalidBlueprintId);

  REQUIRE(
      fixture.packageManager.unload("SlotImpl", false, InvalidNodeId, true));
  REQUIRE(pkg->status == LoadStatus::Disabled);
  REQUIRE(pkg->library == nullptr);
  REQUIRE(fixture.run_ctx.blueprints.find("SlotImpl::Answer") ==
          InvalidBlueprintId);
  // Slot node itself remains alive, just empty.
  const auto *slotNode = fixture.run_ctx.nodes.registry.get(slot.id());
  REQUIRE(slotNode != nullptr);
  REQUIRE(slotNode->choice == InvalidBlueprintId);

  // Re-enabling makes the implementation selectable again.
  REQUIRE(fixture.packageManager.enable("SlotImpl"));
  REQUIRE(fixture.run_ctx.blueprints.find("SlotImpl::Answer") !=
          InvalidBlueprintId);
  REQUIRE(slot.select("Answer"));
  REQUIRE(slot.ref()->value() == 42);
}

TEST(Package_AsyncUnloadCompletesInMaintain, RuntimeFixture,
     "Если узел пакета ещё не готов к уничтожению, выгрузка ждёт в Unloading и "
     "завершается в maintain().") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Empty");
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  const BlueprintId emptyBp = fixture.run_ctx.blueprints.find("Empty");
  const NodeId branch =
      fixture.run_ctx.nodes.builder.add(fixture.root, emptyBp, "e1");

  struct Blocker {
    bool ready = false;
  };
  auto branchBuild = fixture.build(branch);
  auto blocker = branchBuild.emplace<Blocker>("blocker");
  blocker.readyToDestroy([](const Blocker &self) { return self.ready; });
  Blocker *blockerPtr = blocker.get();

  // Unload starts retiring, but library stays open until blocker is ready.
  REQUIRE(!fixture.packageManager.unload("Empty", false, InvalidNodeId, true));
  const auto *pkg = fixture.packageManager.findCandidate("Empty");
  REQUIRE(pkg->status == LoadStatus::Unloading);
  REQUIRE(pkg->library != nullptr);

  fixture.run_ctx.nodes.ops.maintain();
  REQUIRE(pkg->status == LoadStatus::Unloading);
  REQUIRE(pkg->library != nullptr);

  blockerPtr->ready = true;
  fixture.run_ctx.nodes.ops.maintain();
  REQUIRE(pkg->status == LoadStatus::Disabled);
  REQUIRE(pkg->library == nullptr);
  REQUIRE(fixture.run_ctx.blueprints.find("Empty") == InvalidBlueprintId);
}

TEST(Package_HostAndViewExportsAndConfigParam, RuntimeFixture,
     "PackageHost публикует Packages как FileSet, даёт PackagesView, "
     "list/info/rescan и bool-параметры пакетов.") {
  TempDir dir("host");
  writeTextFile(dir.path / "Alpha" / "package.toml", "id = \"Alpha\"\n"
                                                     "name = \"Alpha Pack\"\n"
                                                     "version = \"0.5.0\"\n");

  fixture.packageManager.scanDirectory(dir.path);
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Provider");
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Consumer");
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  PackageHost host(fixture.run_ctx.nodes, fixture.packageManager, fixture.root);

  // No child Package nodes and no spurious choice param or branch-lifecycle
  // duplicates on Packages.
  REQUIRE(fixture.run_ctx.nodes.registry.children(host.node()).empty());
  REQUIRE(fixture.run_ctx.nodes.exports.find(host.node(), "package") ==
          InvalidExportId);
  REQUIRE(fixture.run_ctx.nodes.exports.find(host.node(), "start") ==
          InvalidExportId);
  REQUIRE(fixture.run_ctx.nodes.exports.find(host.node(), "stop") ==
          InvalidExportId);

  // PackagesView through NodeBuild::packages() sees all packages and
  // requiredBy.
  auto view = fixture.build(fixture.root).packages();
  REQUIRE(view.exists());
  const auto providerInfo = view.info("Provider");
  REQUIRE(providerInfo.has_value());
  REQUIRE(providerInfo->requiredBy.size() == 1);
  REQUIRE(providerInfo->requiredBy[0] == "Consumer");

  // Exported `list` action emits structured array.
  const ExportId listId =
      fixture.run_ctx.nodes.exports.find(host.node(), "list");
  REQUIRE(listId != InvalidExportId);
  ActionContext listCtx{host.node()};
  fixture.run_ctx.nodes.exports.invoke(listId, listCtx);
  REQUIRE(listCtx.output().size() == 1);
  const auto *listVal = std::get_if<Value>(&listCtx.output()[0]);
  REQUIRE(listVal != nullptr);
  REQUIRE(listVal->is<Array>());
  REQUIRE(listVal->require<Array>().size() == 3);

  // Live branches built via Builder appear in PackagesView::info().instances.
  const BlueprintId providerBp = fixture.run_ctx.blueprints.find("Provider");
  const NodeId branch =
      fixture.run_ctx.nodes.builder.add(fixture.root, providerBp, "p1");
  REQUIRE(fixture.run_ctx.nodes.registry.get(branch) != nullptr);
  const auto withInst = view.info("Provider");
  REQUIRE(withInst->instances.size() == 1);
  REQUIRE(withInst->instances[0].name == "p1");

  fixture.run_ctx.nodes.builder.del(fixture.root, branch);
  fixture.run_ctx.nodes.ops.maintain();
  REQUIRE(fixture.run_ctx.nodes.registry.get(branch) == nullptr);

  // Flat FileSet bool exports directly on Packages reject breaking
  // dependencies and update `paths` + aggregated status.
  ExportsView exportsView{fixture.run_ctx.nodes};
  auto &rawExports = fixture.run_ctx.nodes.exports;
  const ExportId providerEnabled = rawExports.find(host.node(), "Provider");
  const ExportId consumerEnabled = rawExports.find(host.node(), "Consumer");
  const ExportId pathsId = rawExports.find(host.node(), "paths");
  REQUIRE(providerEnabled != InvalidExportId);
  REQUIRE(consumerEnabled != InvalidExportId);
  REQUIRE(pathsId != InvalidExportId);
  REQUIRE(rawExports.value<bool>(providerEnabled) == true);
  REQUIRE(rawExports.value(pathsId).require<Array>().size() == 3);

  const auto rejected =
      exportsView.set(exportsView.resolveExport(providerEnabled), Value{false});
  REQUIRE(!rejected);
  REQUIRE(fixture.packageManager.findCandidate("Provider")->status ==
          LoadStatus::Loaded);

  const auto disabledConsumer =
      exportsView.set(exportsView.resolveExport(consumerEnabled), Value{false});
  REQUIRE(disabledConsumer);
  REQUIRE(fixture.packageManager.findCandidate("Consumer")->status ==
          LoadStatus::Disabled);

  const auto disabledProvider =
      exportsView.set(exportsView.resolveExport(providerEnabled), Value{false});
  REQUIRE(disabledProvider);
  REQUIRE(fixture.packageManager.findCandidate("Provider")->status ==
          LoadStatus::Disabled);
  REQUIRE(rawExports.value(pathsId).require<Array>().size() == 1);

  const auto *hostStatus = fixture.run_ctx.nodes.ops.status(host.node());
  REQUIRE(hostStatus != nullptr);
  REQUIRE(hostStatus->read().state == Status::State::Ready);
  REQUIRE(hostStatus->read().detail == "1/3 loaded");

  REQUIRE(
      exportsView.set(exportsView.resolveExport(providerEnabled), Value{true}));
  REQUIRE(hostStatus->read().detail == "2/3 loaded");

  // Rescan picks up newly added package directory and exports its bool param on
  // Packages without creating child nodes.
  writeTextFile(dir.path / "Beta" / "package.toml", "id = \"Beta\"\n"
                                                    "version = \"0.1.0\"\n");
  const ExportId rescanId =
      fixture.run_ctx.nodes.exports.find(host.node(), "rescan");
  ActionContext rescanCtx{host.node()};
  fixture.run_ctx.nodes.exports.invoke(rescanId, rescanCtx);
  REQUIRE(fixture.packageManager.findCandidate("Beta") != nullptr);
  REQUIRE(fixture.run_ctx.nodes.exports.find(host.node(), "Beta") !=
          InvalidExportId);
  REQUIRE(fixture.run_ctx.nodes.registry.children(host.node()).empty());
}

TEST(Package_EnableCallbackAndLifecycleLogs, RuntimeFixture,
     "Включение через PackageHost вызывает onEnabled с загруженными пакетами, "
     "а создание/удаление узлов и пакетов попадают в лог.") {
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Provider");
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Consumer");
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  PackageHost host(fixture.run_ctx.nodes, fixture.packageManager, fixture.root);

  std::vector<std::string> enabledCalls;
  host.onEnabled([&](std::span<const std::string> loaded) {
    for (const auto &id : loaded) {
      enabledCalls.push_back(id);
      const auto *candidate = fixture.packageManager.findCandidate(id);
      if (candidate && candidate->compositionBlueprint != InvalidBlueprintId)
        fixture.run_ctx.nodes.builder.add(
            fixture.root, candidate->compositionBlueprint, "rebuilt");
    }
  });

  const BlueprintId consumerBp = fixture.run_ctx.blueprints.find("Consumer");
  REQUIRE(consumerBp != InvalidBlueprintId);
  const NodeId initial =
      fixture.run_ctx.nodes.builder.add(fixture.root, consumerBp, "c1");
  REQUIRE(fixture.run_ctx.nodes.registry.get(initial) != nullptr);

  std::vector<std::string> logs;
  MessageSubscription subscription(
      [&](const Message &msg) { logs.emplace_back(msg.text); });

  const ExportId disableId =
      fixture.run_ctx.nodes.exports.find(host.node(), "disable");
  const ExportId enableId =
      fixture.run_ctx.nodes.exports.find(host.node(), "enable");
  REQUIRE(disableId != InvalidExportId);
  REQUIRE(enableId != InvalidExportId);

  // Cascade disable unloads Consumer and Provider and logs removed nodes +
  // unloaded packages.
  {
    ActionContext ctx{host.node()};
    std::array<Value, 2> args{Value{std::string("Provider")}, Value{true}};
    fixture.run_ctx.nodes.exports.invoke(disableId, ctx, args);
  }
  REQUIRE(fixture.packageManager.findCandidate("Consumer")->status ==
          LoadStatus::Disabled);
  REQUIRE(fixture.packageManager.findCandidate("Provider")->status ==
          LoadStatus::Disabled);
  REQUIRE(fixture.run_ctx.nodes.registry.get(initial) == nullptr);

  const auto hasLog = [&](std::string_view needle) {
    return std::ranges::any_of(logs, [&](const std::string &line) {
      return line.find(needle) != std::string::npos;
    });
  };
  REQUIRE(hasLog("removed node 'Consumer:c1'"));
  REQUIRE(hasLog("Disabled package 'Consumer'"));
  REQUIRE(hasLog("Disabled package 'Provider'"));
  REQUIRE(fixture.packageManager.findCandidate("Consumer")->library != nullptr);
  REQUIRE(fixture.packageManager.findCandidate("Provider")->library != nullptr);

  logs.clear();

  // Recursive enable reloads Provider then Consumer, invokes onEnabled,
  // rebuilds branches and logs them.
  {
    ActionContext ctx{host.node()};
    std::array<Value, 2> args{Value{std::string("Consumer")}, Value{true}};
    fixture.run_ctx.nodes.exports.invoke(enableId, ctx, args);
  }
  REQUIRE(enabledCalls.size() == 2);
  REQUIRE(enabledCalls[0] == "Provider");
  REQUIRE(enabledCalls[1] == "Consumer");
  REQUIRE(hasLog("Loaded package 'Provider'"));
  REQUIRE(hasLog("Loaded package 'Consumer'"));
  REQUIRE(hasLog("added node 'Consumer:rebuilt'"));

  // Enabling an already loaded package does not re-trigger onEnabled.
  enabledCalls.clear();
  {
    ActionContext ctx{host.node()};
    std::array<Value, 2> args{Value{std::string("Consumer")}, Value{false}};
    fixture.run_ctx.nodes.exports.invoke(enableId, ctx, args);
  }
  REQUIRE(enabledCalls.empty());
}

TEST(Package_RestartRequiredAndCloseLibrary, RuntimeFixture,
     "RestartRequired не сносит живой пакет, а обычный disable держит .so до "
     "явной выгрузки при удалении плагина.") {
  TempDir dir("restart");
  writeTextFile(dir.path / "CoreData" / "package.toml",
                "id = \"CoreData\"\n"
                "version = \"1.0.0\"\n"
                "lifecycle = \"restart\"\n");

  fixture.packageManager.scanDirectory(dir.path);
  fixture.packageManager.scanDirectory(std::string(LATTICE_TEST_PACKAGES) +
                                       "/Empty");
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();

  PackageHost host(fixture.run_ctx.nodes, fixture.packageManager, fixture.root);
  auto view = fixture.build(fixture.root).packages();

  // RestartRequired keeps status Loaded and marks pendingRestart.
  REQUIRE(fixture.packageManager.disable("CoreData"));
  const auto infoDisabled = view.info("CoreData");
  REQUIRE(infoDisabled.has_value());
  REQUIRE(infoDisabled->status == LoadStatus::Loaded);
  REQUIRE(!infoDisabled->enabled);
  REQUIRE(infoDisabled->lifecycle == PackageLifecycle::RestartRequired);
  REQUIRE(infoDisabled->pendingRestart);

  // Re-enabling clears pendingRestart.
  REQUIRE(fixture.packageManager.enable("CoreData"));
  const auto infoReenabled = view.info("CoreData");
  REQUIRE(infoReenabled.has_value());
  REQUIRE(infoReenabled->enabled);
  REQUIRE(!infoReenabled->pendingRestart);

  // Regular disable keeps library mapped; explicit closeLibrary unloads it
  // afterwards.
  const auto *empty = fixture.packageManager.findCandidate("Empty");
  REQUIRE(empty != nullptr);
  REQUIRE(empty->library != nullptr);
  REQUIRE(fixture.packageManager.disable("Empty"));
  REQUIRE(empty->status == LoadStatus::Disabled);
  REQUIRE(empty->library != nullptr);

  REQUIRE(fixture.packageManager.unload("Empty", false, InvalidNodeId, true));
  REQUIRE(empty->library == nullptr);
}

TEST(Package_StartupLoadAllowsRestartRequiredAndEnabledIsParam, RuntimeFixture,
     "loadStartup загружает RestartRequired пакет с зависимостями; enabled у "
     "PackageHost — обычный параметр, не accessor.") {
  TempDir dir("startup");
  writeTextFile(dir.path / "BootBase" / "package.toml",
                "id = \"BootBase\"\n"
                "version = \"1.0.0\"\n");
  writeTextFile(dir.path / "BootMain" / "package.toml",
                "id = \"BootMain\"\n"
                "version = \"1.0.0\"\n"
                "lifecycle = \"restart\"\n"
                "[dependencies]\n"
                "BootBase = \">=1.0.0 <2.0.0\"\n");

  fixture.packageManager.discover(dir.path);
  fixture.packageManager.discover(std::string(LATTICE_TEST_PACKAGES) +
                                  "/Empty");
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();
  // Discover leaves all packages disabled until enabled explicitly or via
  // loadStartup.
  REQUIRE(fixture.packageManager.findCandidate("BootBase")->status ==
          LoadStatus::Disabled);
  REQUIRE(fixture.packageManager.findCandidate("Empty")->status ==
          LoadStatus::Disabled);

  std::vector<std::string> loaded;
  REQUIRE(fixture.packageManager.loadStartup("BootMain", &loaded));
  REQUIRE((loaded == std::vector<std::string>{"BootBase", "BootMain"}));
  REQUIRE(fixture.packageManager.findCandidate("BootBase")->status ==
          LoadStatus::Loaded);
  REQUIRE(fixture.packageManager.findCandidate("BootMain")->status ==
          LoadStatus::Loaded);

  NodeId activeHost = fixture.root;
  PackageHost host(fixture.run_ctx.nodes, fixture.packageManager, fixture.root,
                   &activeHost);
  const ExportId enabledId =
      fixture.run_ctx.nodes.exports.find(host.node(), "BootMain");
  REQUIRE(enabledId != InvalidExportId);
  const auto *exportMeta = fixture.run_ctx.nodes.exports.get(enabledId);
  REQUIRE(exportMeta != nullptr);
  REQUIRE(!exportMeta->accessor);

  // Explicit `enabled = false` in package.toml is respected even by
  // scanDirectory.
  TempDir explicitOff("explicit_off");
  writeTextFile(explicitOff.path / "OffPack" / "package.toml",
                "id = \"OffPack\"\n"
                "version = \"1.0.0\"\n"
                "enabled = false\n");
  fixture.packageManager.scanDirectory(explicitOff.path);
  fixture.packageManager.checkCandidates();
  fixture.packageManager.loadCandidates();
  const auto *offCand = fixture.packageManager.findCandidate("OffPack");
  REQUIRE(offCand != nullptr);
  REQUIRE(!offCand->enabled);
  REQUIRE(offCand->status == LoadStatus::Disabled);

  Runtime runtime;
  runtime.bootstrap("BootMain").bootstrapArg("agent");
}

} // namespace Lattice