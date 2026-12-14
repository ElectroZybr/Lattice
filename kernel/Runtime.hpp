#pragma once

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <csignal>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <Lattice/kernel/Consts.hpp>
#include <Lattice/kernel/Context.hpp>
#include <Lattice/kernel/DLLoader.hpp>
#include <Lattice/kernel/Node.hpp>
#include <Lattice/kernel/NodeViews.hpp>
#include <Lattice/kernel/PackageHost.hpp>
#include <Lattice/kernel/PackageManager.hpp>
#include <Lattice/kernel/Requirements.hpp>
#include <Lattice/kernel/ServiceAPI.hpp>
#include <lattice-messages/Messages.hpp>
#include <lattice-tools/Charconv.hpp>
#include <lattice-tools/Exception.hpp>

namespace Lattice {

class Runtime {
  struct OverrideArg {
    std::string path;
    std::string rawValue;
  };

  static constexpr std::string_view tag = "Runtime";
  Context run_ctx;
  NodeId root = InvalidNodeId;
  NodeId host = InvalidNodeId;
  DLLoader dlLoader;
  PackageManager packageManager;
  std::unique_ptr<PackageHost> packageHost;
  std::string bootstrapPackage_;
  std::optional<std::string> bootstrapArg_;
  std::atomic<bool> running{true};
  inline static volatile std::sig_atomic_t interrupted = 0;

public:
  Runtime() : packageManager(run_ctx.nodes, dlLoader) {
    root = run_ctx.nodes.factory.folder(InvalidNodeId, "Root");
    packageHost = std::make_unique<PackageHost>(run_ctx.nodes, packageManager,
                                                root, &host);
    packageHost->onEnabled(
        [this](std::span<const std::string>) { startWorkers(); });

    ::NodeBuild node{root, run_ctx.nodes};
    node.globalAction("dumpBlueprints",
                      [this] { run_ctx.blueprints.dumpTree(); });
    const ExportId quit = node.globalAction("quit", [this] { requestExit(); });
    node.globalAlias("exit", quit);
    node.globalAction<std::string, std::optional<std::string>>(
        "add",
        [this](ActionContext &context, std::string blueprint,
               std::optional<std::string> name) {
          addChild(context.node(), blueprint, name.value_or(std::string{}));
        },
        {"type", "name"});
    node.globalAction<std::string, std::optional<std::string>>(
        "del",
        [this](ActionContext &context, std::string blueprint,
               std::optional<std::string> name) {
          delChild(context.node(), blueprint, name);
        },
        {"type", "name"});
  }

  Runtime &bootstrap(std::string packageId) {
    bootstrapPackage_ = std::move(packageId);
    return *this;
  }

  Runtime &bootstrapArg(std::string arg) {
    bootstrapArg_ = std::move(arg);
    return *this;
  }

  int run(int argc, char **argv) {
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
      std::string bootPkg = bootstrapPackage_;
      std::optional<std::string> bootArg = bootstrapArg_;
      std::vector<OverrideArg> overrides;

      const auto parseOverride = [&](std::string_view expr) {
        const size_t eq = expr.find('=');
        if (eq == std::string_view::npos || eq == 0)
          throw Exception<Runtime>("Expected <path>=<value>, got '{}'", expr);
        overrides.push_back({std::string(expr.substr(0, eq)),
                             std::string(expr.substr(eq + 1))});
      };

      for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--verbose" || arg == "-v") {
        } else if (arg == "--boot") {
          if (++i >= argc)
            throw Exception<Runtime>("missing package id for {}", arg);
          bootPkg = argv[i];
        } else if (arg.starts_with("--boot=")) {
          bootPkg = std::string(arg.substr(7));
        } else if (arg == "--boot-arg") {
          if (++i >= argc)
            throw Exception<Runtime>("missing value for {}", arg);
          bootArg = argv[i];
        } else if (arg.starts_with("--boot-arg=")) {
          bootArg = std::string(arg.substr(11));
        } else if (arg == "--set" || arg == "-s") {
          if (++i >= argc)
            throw Exception<Runtime>("missing <path>=<value> for {}", arg);
          parseOverride(argv[i]);
        } else if (arg.starts_with("--set=")) {
          parseOverride(arg.substr(6));
        }
      }

      if (bootPkg.empty())
        throw Exception<Runtime>(
            "No bootstrap package configured (pass --boot <package>)");

      { // обнаружение и загрузка bootstrap-пакета
        MessageScope scope(tag, "System loading");
        packageManager.discover("packages");
        packageManager.loadStartup(bootPkg);
        packageHost->sync();
        scope.finish("Loaded");
      }

      NodeId bootNode = InvalidNodeId;
      { // сборка bootstrap-ветки
        MessageScope scope(tag, "System build");
        const BlueprintId bp = run_ctx.blueprints.resolve(bootPkg);
        if (bp == InvalidBlueprintId)
          throw Exception<Runtime>(
              "Bootstrap package '{}' provides no composition blueprint",
              bootPkg);
        bootNode = run_ctx.nodes.builder.add(root, bp);
        scope.finish("Build finished");
      }

      { // загрузка мира bootstrap-пакетом
        MessageScope scope(tag, "System boot");
        invokeBootstrap(bootNode, bootPkg, bootArg);
        packageManager.finishUnloads();
        run_ctx.nodes.ops.maintain();
        packageHost->sync();
        scope.finish("Boot finished");
      }

      applyOverrides(overrides);

      auto findActiveHost = [&]() -> NodeId {
        std::vector<NodeId> hosts;
        for (NodeId id : run_ctx.nodes.ops.services(root)) {
          const auto *node = run_ctx.nodes.registry.get(id);
          if (!node || node->state == NodeState::Retiring)
            continue;
          auto *service = resolveService(id);
          if (service && service->launch() == ServiceLaunch::Host)
            hosts.push_back(id);
        }
        if (hosts.size() > 1) {
          std::string list;
          for (NodeId id : hosts)
            list += "\n- " + run_ctx.nodes.ops.stringPath(id);
          throw Exception<Runtime>("Multiple host services active; keep one:{}",
                                   list);
        }
        return hosts.empty() ? InvalidNodeId : hosts.front();
      };

      { // запуск сервисов
        MessageScope scope(tag, "System start");
        for (NodeId id : run_ctx.nodes.ops.services(root)) {
          auto *service = resolveService(id);
          if (!service || service->launch() == ServiceLaunch::Host ||
              service->running())
            continue;
          service->start();
          Message::info(tag, "Started service '{}'",
                        run_ctx.nodes.ops.stringPath(id));
        }
        (void)findActiveHost();
        scope.finish("Start finished");
      }

      while (running && !interrupted) {
        run_ctx.nodes.ops.maintain();
        packageManager.finishUnloads();
        if (const NodeId nextHost = findActiveHost();
            nextHost != InvalidNodeId) {
          host = nextHost;
          const uint64_t hostGen = run_ctx.nodes.registry.generation(host);
          Message::info(tag, "Host service '{}'",
                        run_ctx.nodes.ops.stringPath(host));
          if (auto *service = resolveService(host))
            service->enter(run_ctx.nodes.ops, [] { return interrupted != 0; });
          const auto *hostNode = run_ctx.nodes.registry.get(host);
          const bool hostRetired =
              !hostNode || run_ctx.nodes.registry.generation(host) != hostGen ||
              hostNode->state == NodeState::Retiring;
          host = InvalidNodeId;
          run_ctx.nodes.ops.maintain();
          packageManager.finishUnloads();
          packageHost->sync();
          if (!hostRetired)
            running = false;
          continue;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
      }
      stopAll();
      return 0;
    } catch (const std::exception &error) {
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
      if (run_ctx.nodes.registry.require(candidate).name != instanceName)
        continue;
      if (id != InvalidNodeId)
        throw Exception<Runtime>("Ambiguous service '{}': '{}' and '{}'",
                                 instanceName, run_ctx.nodes.ops.stringPath(id),
                                 run_ctx.nodes.ops.stringPath(candidate));
      id = candidate;
    }
    auto *service = id == InvalidNodeId ? nullptr : resolveService(id);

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

  void reportException(const std::exception &error) const {
    Message::exception(tag, error);
    Message::error(tag, "Critical error. Application terminated.");
  }

  void reportUnknownException() const {
    Message::exception(tag, "Unhandled non-standard exception");
    Message::error(tag, "Critical error. Application terminated.");
  }

private:
  ServiceAPI *resolveService(NodeId id) {
    return run_ctx.nodes.ops.service(id);
  }

  // A startup branch has at most one service: its root object or one declared
  // with ObjectBuild::service anywhere in the branch. Several are ambiguous.
  ServiceAPI *branchService(NodeId branch) {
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

  NodeId addChild(NodeId parent, std::string_view blueprint,
                  std::string_view name) {
    const BlueprintId id = run_ctx.blueprints.resolve(blueprint);
    if (id == InvalidBlueprintId)
      throw Exception<Runtime>("Unknown blueprint '{}'", blueprint);

    const NodeId branch = run_ctx.nodes.builder.add(parent, id, name);
    if (parent == root) {
      if (const ExportId load = run_ctx.nodes.exports.find(branch, "load");
          load != InvalidExportId) {
        const ResolvedExport action = run_ctx.nodes.exports.resolve(load);
        if (action.invoke && action.requiredArguments == 0) {
          ActionContext context{branch};
          action.invoke(action.object, context, {});
        }
      }
      if (auto *service = branchService(branch)) {
        if (service->launch() != ServiceLaunch::Host) {
          service->start();
          Message::info(tag, "Started service '{}{}'", blueprint,
                        name.empty() ? std::string{}
                                     : ("." + std::string(name)));
        }
      }
    }
    return branch;
  }

  void delChild(NodeId parent, std::string_view blueprint,
                const std::optional<std::string> &name) {
    const BlueprintId type = run_ctx.blueprints.resolve(blueprint);
    if (type == InvalidBlueprintId)
      throw Exception<Runtime>("Unknown blueprint '{}'", blueprint);

    std::vector<NodeId> matches;
    for (NodeId child : run_ctx.nodes.registry.children(parent)) {
      const auto &node = run_ctx.nodes.registry.require(child);
      if (node.state == NodeState::Retiring ||
          !run_ctx.blueprints.isA(node.bp, type) ||
          (name && node.name != *name))
        continue;

      matches.push_back(child);
    }

    if (matches.size() > 1) {
      std::string list;
      for (const NodeId id : matches)
        list += "\n- " + run_ctx.nodes.ops.stringPath(id);
      throw Exception<Runtime>(
          "Child '{}' is ambiguous under node #{}; choose one of:{}", blueprint,
          parent, list);
    }

    const NodeId selected = matches.empty() ? InvalidNodeId : matches.front();

    if (selected == InvalidNodeId) {
      if (name)
        throw Exception<Runtime>("Child '{}:{}' not found under node #{}",
                                 blueprint, *name, parent);

      throw Exception<Runtime>("Child '{}' not found under node #{}", blueprint,
                               parent);
    }

    if (host != InvalidNodeId && run_ctx.nodes.registry.get(host)) {
      const auto closure = run_ctx.nodes.ops.collectRemovalClosure(selected);
      if (std::ranges::find(closure, host) != closure.end())
        throw Exception<Runtime>(
            "Cannot remove '{}': it owns or serves the active host service",
            run_ctx.nodes.ops.stringPath(selected));
    }

    run_ctx.nodes.builder.del(parent, selected);
  }

  void invokeBootstrap(NodeId bootNode, std::string_view bootPkg,
                       const std::optional<std::string> &arg) {
    ExportId actionId = run_ctx.nodes.exports.find(bootNode, "boot");
    if (actionId == InvalidExportId)
      actionId = run_ctx.nodes.exports.find(bootNode, "load");
    if (actionId == InvalidExportId) {
      if (arg)
        throw Exception<Runtime>(
            "Bootstrap '{}' has no 'boot' or 'load' action", bootPkg);
      return;
    }
    const ResolvedExport action = run_ctx.nodes.exports.resolve(actionId);
    if (!action.invoke)
      return;
    Message::info(tag, "Booting through '{}'", bootPkg);
    ActionContext context{bootNode};
    if (arg) {
      if (action.argumentTypes.empty() ||
          !action.argumentTypes[0].is<std::string>())
        throw Exception<Runtime>(
            "Bootstrap action of '{}' does not accept a string argument",
            bootPkg);
      const Value argValue{*arg};
      action.invoke(action.object, context, {&argValue, 1});
      return;
    }
    if (action.requiredArguments > 0)
      throw Exception<Runtime>(
          "Bootstrap action of '{}' requires {} argument(s)", bootPkg,
          action.requiredArguments);
    action.invoke(action.object, context, {});
  }

  ExportId resolveParamPath(std::string_view path) {
    while (path.starts_with('/'))
      path.remove_prefix(1);
    if (path.empty() || path.ends_with('/'))
      throw Exception<Runtime>("Invalid parameter path '{}'", path);
    const std::string normalized = "/" + std::string(path);
    std::vector<std::string> candidates;
    const ExportId id =
        ExportsView{run_ctx.nodes}.findLinked(root, normalized, candidates);
    if (!candidates.empty()) {
      std::string list;
      for (const auto &c : candidates)
        list += "\n- " + c;
      throw Exception<Runtime>(
          "Ambiguous parameter path '{}'; choose one of:{}", path, list);
    }
    const Export *entry = run_ctx.nodes.exports.get(id);
    if (!entry || entry->owner == InvalidNodeId ||
        entry->kind != ExportKind::Param)
      throw Exception<Runtime>("Unknown parameter '{}'", path);
    return id;
  }

  template <class Vec>
  static Vec parseVectorValue(std::string_view raw, std::string_view path) {
    auto trim = [](std::string_view s) {
      while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
      while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.remove_suffix(1);
      return s;
    };
    raw = trim(raw);
    if (raw.size() >= 2 && raw.front() == '[' && raw.back() == ']') {
      raw.remove_prefix(1);
      raw.remove_suffix(1);
    }
    Vec result{};
    size_t pos = 0;
    for (int idx = 0; idx < result.length(); ++idx) {
      const size_t comma = raw.find(',', pos);
      if ((idx + 1 < result.length() && comma == std::string_view::npos) ||
          (idx + 1 == result.length() && comma != std::string_view::npos))
        throw Exception<Runtime>("Expected {} components for '{}', got '{}'",
                                 result.length(), path, raw);
      const std::string_view token =
          trim(comma == std::string_view::npos ? raw.substr(pos)
                                               : raw.substr(pos, comma - pos));
      float component = 0.0f;
      const auto [end, ec] = Lattice::fromChars(
          token.data(), token.data() + token.size(), component);
      if (ec != std::errc{} || end != token.data() + token.size() ||
          !std::isfinite(component))
        throw Exception<Runtime>("Invalid vector component '{}' for '{}'",
                                 token, path);
      result[idx] = component;
      pos = comma + 1;
    }
    return result;
  }

  static Value parseOverrideValue(std::string_view raw, const Value &current,
                                  std::string_view path) {
    if (current.is<std::string>())
      return Value{std::string(raw.starts_with("\\&") ? raw.substr(1) : raw)};
    if (current.is<bool>()) {
      if (raw == "true" || raw == "1" || raw == "on")
        return Value{true};
      if (raw == "false" || raw == "0" || raw == "off")
        return Value{false};
      throw Exception<Runtime>("Expected bool for '{}', got '{}'", path, raw);
    }
    if (current.is<int64_t>()) {
      int64_t v = 0;
      const auto [end, ec] =
          Lattice::fromChars(raw.data(), raw.data() + raw.size(), v);
      if (ec != std::errc{} || end != raw.data() + raw.size())
        throw Exception<Runtime>("Expected integer for '{}', got '{}'", path,
                                 raw);
      return Value{v};
    }
    if (current.is<double>()) {
      double v = 0.0;
      const auto [end, ec] =
          Lattice::fromChars(raw.data(), raw.data() + raw.size(), v);
      if (ec != std::errc{} || end != raw.data() + raw.size() ||
          !std::isfinite(v))
        throw Exception<Runtime>("Expected number for '{}', got '{}'", path,
                                 raw);
      return Value{v};
    }
    if (current.is<glm::vec2>())
      return Value{parseVectorValue<glm::vec2>(raw, path)};
    if (current.is<glm::vec3>())
      return Value{parseVectorValue<glm::vec3>(raw, path)};
    if (current.is<glm::vec4>())
      return Value{parseVectorValue<glm::vec4>(raw, path)};
    throw Exception<Runtime>("Parameter '{}' type does not support --set",
                             path);
  }

  void applyOverrides(const std::vector<OverrideArg> &overrides) {
    for (const auto &item : overrides) {
      const ExportId id = resolveParamPath(item.path);
      if (item.rawValue.starts_with('&')) {
        const std::string_view targetName =
            std::string_view(item.rawValue).substr(1);
        const NodeId owner = run_ctx.nodes.exports.get(id)->owner;
        std::vector<std::string> candidates;
        const ExportId target = ExportsView{run_ctx.nodes}.findLinked(
            owner, targetName, candidates);
        if (!candidates.empty()) {
          std::string list;
          for (const auto &c : candidates)
            list += "\n- " + c;
          throw Exception<Runtime>(
              "Ambiguous link target '{}' for '{}'; choose one of:{}",
              item.rawValue, item.path, list);
        }
        if (target == InvalidExportId)
          throw Exception<Runtime>("Unknown link target '{}' for '{}'",
                                   item.rawValue, item.path);
        if (const auto res =
                run_ctx.nodes.exports.follow(id, target, targetName);
            !res)
          throw Exception<Runtime>("Cannot link '{}' to '{}': {}", item.path,
                                   item.rawValue, res.rejection().message);
        continue;
      }
      const Value parsed = parseOverrideValue(
          item.rawValue, run_ctx.nodes.exports.value(id), item.path);
      if (const auto res = run_ctx.nodes.exports.overrideValue(id, parsed);
          !res)
        throw Exception<Runtime>("Cannot override '{}': {}", item.path,
                                 res.rejection().message);
    }
  }

  void startWorkers() {
    for (NodeId id : run_ctx.nodes.ops.services(root)) {
      auto *service = resolveService(id);
      if (!service || service->running())
        continue;
      if (service->launch() == ServiceLaunch::Host)
        continue;
      service->start();
      Message::info(tag, "Started service '{}'",
                    run_ctx.nodes.ops.stringPath(id));
    }
  }

  void requestExit() {
    running = false;

    if (host == InvalidNodeId)
      return;

    if (auto *service = resolveService(host))
      service->stop();
    else if (auto *service = branchService(host))
      service->stop();
  }

  void stopAll() {
    running = false;

    auto services = run_ctx.nodes.ops.services(root);

    for (auto it = services.rbegin(); it != services.rend(); ++it)
      if (auto *service = resolveService(*it))
        service->stop();
  }
};

} // namespace Lattice
