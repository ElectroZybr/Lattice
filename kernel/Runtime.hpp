#pragma once

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <csignal>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Lattice/kernel/ServiceAPI.hpp>
#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/PackageHost.hpp>
#include <Lattice/kernel/PackageManager.hpp>
#include <Lattice/kernel/StartupConfig.hpp>
#include <Lattice/kernel/Requirements.hpp>
#include <Lattice/kernel/Node.hpp>
#include <lattice-tools/Exception.hpp>
#include <Lattice/kernel/DLLoader.hpp>
#include <Lattice/kernel/Context.hpp>
#include <Lattice/kernel/NodeViews.hpp>
#include <lattice-sysinfo/Output.hpp>
#include "lattice-logger/LogScope.hpp"
#include "lattice-logger/LogMode.hpp"
#include "lattice-logger/Logger.hpp"


namespace Lattice {

class Runtime {
    struct StartupBranch {
        NodeId node = InvalidNodeId;
        std::string type;
        std::string name;
        bool host = false;
    };

    static constexpr std::string_view tag = "Runtime";
    Context run_ctx;
    NodeId root = InvalidNodeId;
    NodeId host = InvalidNodeId;
    DLLoader dlLoader;
    PackageManager packageManager;
    std::unique_ptr<PackageHost> packageHost;
    std::vector<StartupEntry> startupEntries_;
    std::atomic<bool> running{true};
    inline static volatile std::sig_atomic_t interrupted = 0;
    
public:
    Runtime() : packageManager(run_ctx.nodes, dlLoader) {
        root = run_ctx.nodes.factory.folder(InvalidNodeId, "Root");
        packageHost = std::make_unique<PackageHost>(run_ctx.nodes, packageManager, root, &host);
        packageHost->onEnabled([this](std::span<const std::string> loaded) {
            buildEnabledStartup(loaded);
        });

        ::NodeBuild node{root, run_ctx.nodes};
        node.globalAction("dumpBlueprints", [this] { run_ctx.blueprints.dumpTree(); });
        const ExportId quit = node.globalAction("quit", [this] { requestExit(); });
        node.globalAlias("exit", quit);
        node.globalAction<std::string, std::optional<std::string>>("add",
            [this](ActionContext& context, std::string blueprint, std::optional<std::string> name) {
                addChild(context.node(), blueprint, name.value_or(std::string{}));
            }, {"type", "name"});
        node.globalAction<std::string, std::optional<std::string>>("del",
            [this](ActionContext& context, std::string blueprint, std::optional<std::string> name) {
                delChild(context.node(), blueprint, name);
            }, {"type", "name"});
    }

    int run(int argc, char** argv) {
        interrupted = 0;
        const auto handler = +[](int) { interrupted = 1; };
        const auto previousInt = std::signal(SIGINT, handler);
        const auto previousTerm = std::signal(SIGTERM, handler);
        struct RestoreSignals {
            decltype(previousInt) interruptHandler;
            decltype(previousTerm) terminateHandler;
            ~RestoreSignals() {
                std::signal(SIGINT, interruptHandler);
                std::signal(SIGTERM, terminateHandler);
            }
        } restoreSignals{previousInt, previousTerm};
        try {
            Logger::setDefaultMode(LogMode::Clean | LogMode::OnlyWarn);
            SystemInfo::Output::print();
            std::filesystem::path configPath = "lattice.toml";
            bool benchMode = false;

            for (int i = 1; i < argc; ++i) {
                const std::string_view arg = argv[i];
                if (arg == "--verbose" || arg == "-v") {
                    Logger::setDefaultMode(LogMode::Verbose | LogMode::Gap);
                } else if (arg == "--config" || arg == "-c") {
                    if (++i >= argc)
                        throw Exception<Runtime>("missing path for {}", arg);
                    configPath = argv[i];
                }
            }

            StartupConfig config(configPath);

            { // инициализация ядра
                LogScope scope(tag, "<b>System loading</>");
                // обнаружение и загрузка пакетов
                packageManager.discover("packages");
                packageHost->sync();
                packageManager.checkCandidates();
                packageManager.loadCandidates();
                packageHost->sync();
                scope.finish("<ok>Loaded</>");
            }
            
            const std::vector<StartupBranch> startupBranches = build(config);

            { // стартовые данные после сборки всех веток
                LogScope scope(tag, "<b>System boot</>");
                loadStartup(startupBranches);
                packageManager.finishUnloads();
                run_ctx.nodes.ops.maintain();
                packageHost->sync();
                scope.finish("<ok>Boot finished</>");
            }

            { // запуск сервисов
                LogScope scope(tag, "<b>System start</>");
                for (const auto& branch : startupBranches)
                    startService(branch);
                scope.finish("<ok>Start finished</>");
            }

            if (host != InvalidNodeId) {
                auto* service = branchService(host);
                if (!service) throw Exception<Runtime>("Host branch declares no service");
                service->enter(run_ctx.nodes.ops, [] { return interrupted != 0; });
                run_ctx.nodes.ops.maintain();
            } else {
                while (running && !interrupted) {
                    run_ctx.nodes.ops.maintain();
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            }
            stopAll();
            return 0;
        } catch (const std::exception& error) {
            reportException(error);
        } catch (...) {
            reportUnknownException();
        }
        stopAll();
        return 1;
    }

    void stop(std::string_view instanceName) {
        NodeId id = InvalidNodeId;
        for (auto candidate : run_ctx.nodes.ops.services(root)) {
            if (run_ctx.nodes.registry.require(candidate).name != instanceName) continue;
            if (id != InvalidNodeId)
                throw Exception<Runtime>("Ambiguous service '{}': '{}' and '{}'", instanceName,
                    run_ctx.nodes.ops.stringPath(id), run_ctx.nodes.ops.stringPath(candidate));
            id = candidate;
        }
        auto* service = id == InvalidNodeId ? nullptr : resolveService(id);

        if (!service)
            return;

        service->stop();

        if (id == host)
            host = InvalidNodeId;

        run_ctx.nodes.ops.destroyBranch(id);
    }

    ~Runtime() {
        stopAll();
        run_ctx.nodes.ops.destroyBranch(root);
    }

    void reportException(const std::exception& error) const {
        auto* fatal = dynamic_cast<const ExceptionBase*>(&error);
        Logger::message("\n<err>~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~</>");
        if (fatal)
            Logger::exception(fatal->tag(), "{}", error.what());
        else
            Logger::exception(tag, "Unhandled exception: {}", error.what());
        Logger::message("<err>Critical error. Application terminated.</>");
        Logger::message("Crash log: {}", LogSystem::getPath().string());
        Logger::message("<err>~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~</>\n");
    }

    void reportUnknownException() const {
        Logger::exception(tag, "Unhandled non-standard exception");
    }

private:
    ServiceAPI* resolveService(NodeId id) {
        return run_ctx.nodes.ops.service(id);
    }

    // A startup branch has at most one service: its root object or one declared
    // with ObjectBuild::service anywhere in the branch. Several are ambiguous.
    ServiceAPI* branchService(NodeId branch) {
        const auto services = run_ctx.nodes.ops.services(branch);
        if (services.empty())
            return nullptr;
        if (services.size() > 1) {
            std::string candidates;
            for (NodeId id : services)
                candidates += "\n- " + run_ctx.nodes.ops.stringPath(id);
            throw Exception<Runtime>(
                "Startup branch '{}' declares {} services; keep one per branch:{}",
                run_ctx.nodes.ops.stringPath(branch), services.size(), candidates);
        }
        return resolveService(services.front());
    }

    NodeId addChild(NodeId parent, std::string_view blueprint, std::string_view name) {
        const BlueprintId id = run_ctx.blueprints.resolve(blueprint);
        if (id == InvalidBlueprintId)
            throw Exception<Runtime>("Unknown blueprint '{}'", blueprint);

        const NodeId branch = run_ctx.nodes.builder.add(parent, id, name);
        if (parent == root) {
            if (const ExportId load = run_ctx.nodes.exports.find(branch, "load"); load != InvalidExportId) {
                const ResolvedExport action = run_ctx.nodes.exports.resolve(load);
                if (action.invoke && action.requiredArguments == 0) {
                    ActionContext context{branch};
                    action.invoke(action.object, context, {});
                }
            }
            if (auto* service = branchService(branch)) {
                service->start();
                Logger::info(tag, "Started service '{}{}'", blueprint,
                             name.empty() ? std::string{} : ("." + std::string(name)));
            }
        }
        return branch;
    }

    void delChild(
        NodeId parent,
        std::string_view blueprint,
        const std::optional<std::string>& name
    ) {
        const BlueprintId type = run_ctx.blueprints.resolve(blueprint);
        if (type == InvalidBlueprintId)
            throw Exception<Runtime>("Unknown blueprint '{}'", blueprint);

        NodeId selected = InvalidNodeId;
        for (NodeId child : run_ctx.nodes.registry.children(parent)) {
            const auto& node = run_ctx.nodes.registry.require(child);
            if (node.state == NodeState::Retiring ||
                !run_ctx.blueprints.isA(node.bp, type) ||
                (name && node.name != *name))
                continue;

            if (selected != InvalidNodeId)
                throw Exception<Runtime>(
                    "Child '{}' is ambiguous under node #{}; specify its name",
                    blueprint,
                    parent
                );

            selected = child;
        }

        if (selected == InvalidNodeId) {
            if (name)
                throw Exception<Runtime>(
                    "Child '{}:{}' not found under node #{}",
                    blueprint,
                    *name,
                    parent
                );

            throw Exception<Runtime>(
                "Child '{}' not found under node #{}",
                blueprint,
                parent
            );
        }

        if (host != InvalidNodeId && run_ctx.nodes.registry.get(host)) {
            const auto closure = run_ctx.nodes.ops.collectRemovalClosure(selected);
            if (std::ranges::find(closure, host) != closure.end())
                throw Exception<Runtime>(
                    "Cannot remove '{}': it owns or serves the active host service",
                    run_ctx.nodes.ops.stringPath(selected)
                );
        }

        run_ctx.nodes.builder.del(parent, selected);
    }

    std::vector<StartupBranch> build(const StartupConfig& config) {
        LogScope scope(tag, "<b>System build</>");
        startupEntries_ = config.entries();

        std::vector<StartupBranch> branches;
        auto batch = run_ctx.nodes.builder.begin();
        NodeId startupHost = InvalidNodeId;

        for (const auto& entry : config.entries()) {
            if (!entry.enabled)
                continue;

            const BlueprintId blueprint = run_ctx.blueprints.resolve(entry.type);
            if (blueprint == InvalidBlueprintId) {
                if (const auto* candidate = packageManager.findCandidate(entry.type);
                    candidate && !candidate->enabled) {
                    Logger::warning(tag, "Startup branch '{}' skipped: package is disabled", entry.type);
                    continue;
                }
                throw Exception<Runtime>("Unknown startup blueprint '{}'", entry.type);
            }

            const NodeId node = batch.add(root, blueprint, entry.name);
            branches.push_back({node, entry.type, entry.name, entry.host});

            if (!entry.host)
                continue;

            if (startupHost != InvalidNodeId)
                throw Exception<Runtime>("Runtime already has a host service");

            startupHost = node;
            Logger::info(tag, "Host service '{}'", entry.type);
        }

        batch.commit();
        host = startupHost;
        scope.finish("<ok>Build finished</>");
        return branches;
    }

    void buildEnabledStartup(std::span<const std::string> loaded) {
        if (startupEntries_.empty() || loaded.empty())
            return;

        std::unordered_map<std::string, BlueprintId> loadedByName;
        for (const auto& id : loaded) {
            const auto* candidate = packageManager.findCandidate(id);
            if (!candidate || candidate->compositionBlueprint == InvalidBlueprintId)
                continue;
            const BlueprintId bp = candidate->compositionBlueprint;
            loadedByName.emplace(run_ctx.blueprints.require(bp).name, bp);
            loadedByName.try_emplace(candidate->manifest.id, bp);
        }
        if (loadedByName.empty())
            return;

        auto hasActiveBranch = [&](BlueprintId bp, std::string_view name) {
            for (NodeId child : run_ctx.nodes.registry.children(root)) {
                const auto& node = run_ctx.nodes.registry.require(child);
                if (node.state != NodeState::Retiring && node.bp == bp && node.name == name)
                    return true;
            }
            return false;
        };

        std::vector<StartupBranch> branches;
        auto batch = run_ctx.nodes.builder.begin();
        for (const auto& entry : startupEntries_) {
            if (!entry.enabled || entry.host)
                continue;

            const auto found = loadedByName.find(entry.type);
            if (found == loadedByName.end())
                continue;

            const BlueprintId blueprint = found->second;
            if (hasActiveBranch(blueprint, entry.name))
                continue;

            const NodeId node = batch.add(root, blueprint, entry.name);
            branches.push_back({node, entry.type, entry.name, false});
        }
        if (branches.empty())
            return;

        batch.commit();
        loadStartup(branches);
        for (const auto& branch : branches)
            startService(branch);
    }

    void startService(const StartupBranch& branch) {
        if (branch.host)
            return;

        const auto* node = run_ctx.nodes.registry.get(branch.node);
        if (!node || node->state != NodeState::Active)
            return;

        auto* service = branchService(branch.node);
        if (!service)
            return;

        service->start();
        Logger::info(tag, "Started service '{}.{}'", branch.type, branch.name);
    }

    void requestExit() {
        running = false;

        if (host == InvalidNodeId)
            return;

        if (auto* service = branchService(host))
            service->stop();
    }

    void loadStartup(const std::vector<StartupBranch>& branches) {
        for (const auto& branch : branches) {
            const ExportId load = run_ctx.nodes.exports.find(branch.node, "load");
            if (load == InvalidExportId)
                continue;

            const ResolvedExport action = run_ctx.nodes.exports.resolve(load);
            if (!action.invoke || action.requiredArguments != 0)
                continue;

            Logger::info(tag, "Loading startup data through '{}.{}'", branch.type, branch.name);
            ActionContext context{branch.node};
            action.invoke(action.object, context, {});
        }
    }

    void stopAll() {
        running = false;

        auto services = run_ctx.nodes.ops.services(root);

        for (auto it = services.rbegin(); it != services.rend(); ++it)
            if (auto* service = resolveService(*it))
                service->stop();
    }
};

}
