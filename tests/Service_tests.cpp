#include <Lattice/Composition.hpp>
#include <Lattice/tests/RuntimeFixture.hpp>
#include <atomic>
#include <chrono>
#include <functional>
#include <lattice-test/Tests.hpp>
#include <stdexcept>
#include <thread>
#include <vector>

namespace Lattice {
namespace {
// Ordinary class: no ServiceAPI, no Lattice headers needed by the
// implementation.
struct Worker {
  std::atomic<bool> stop{false};
  std::atomic<int> steps{0};
  std::atomic<int> idles{0};
  inline static int destroyed = 0;
  ~Worker() { ++destroyed; }

  void run() {
    while (!stop) {
      ++steps;
      std::this_thread::yield();
    }
  }
  void runWithIdle(const std::function<void()> &idle) {
    while (!stop) {
      ++steps;
      idle();
      ++idles;
      std::this_thread::yield();
    }
  }
  void requestStop() { stop = true; }
};

struct Consumer {
  explicit Consumer(Worker &worker) : worker(worker) {}
  Worker &worker;
};

ServiceAPI *onlyService(RuntimeFixture &fixture, NodeId branch) {
  auto &nodes = fixture.run_ctx.nodes;
  const auto services = nodes.ops.services(branch);
  return services.size() == 1 ? nodes.ops.service(services.front()) : nullptr;
}

template <class F> bool eventually(F &&condition) {
  for (int i = 0; i < 2000 && !condition(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return condition();
}
} // namespace

TEST(Service_DeclaredInCompositionRunsOrdinaryObject, RuntimeFixture,
     "ObjectBuild::service запускает обычный объект как сервис ветки без "
     "наследования ServiceAPI.") {
  auto branch = fixture.build(fixture.root).branch("sim");
  auto worker = branch.emplace<Worker>("worker");
  worker.service(&Worker::run, &Worker::requestStop);

  auto *service = onlyService(fixture, branch.id());
  REQUIRE(service != nullptr);
  REQUIRE(fixture.run_ctx.nodes.registry.children(worker.id()).empty());
  REQUIRE(fixture.run_ctx.nodes.ops.services(branch.id()).front() ==
          worker.id());
  service->start();
  REQUIRE(eventually([&] { return worker->steps > 0; }));
  service->stop();
  REQUIRE(worker->stop);
  REQUIRE(!service->running());
}

TEST(Service_IdleCallbackIsPassedToRun, RuntimeFixture,
     "run(T&, idle) получает idle callback; в worker-режиме он ничего не "
     "делает.") {
  auto branch = fixture.build(fixture.root).branch("sim");
  auto worker = branch.emplace<Worker>("worker");
  worker.service(&Worker::runWithIdle, &Worker::requestStop);

  auto *service = onlyService(fixture, branch.id());
  REQUIRE(service != nullptr);
  service->start();
  REQUIRE(eventually([&] { return worker->idles > 0; }));
  service->stop();
  REQUIRE(!service->running());
}

TEST(Service_HostIdleMaintainsRuntime, RuntimeFixture,
     "В host-режиме idle обслуживает runtime: retirement завершается во время "
     "run.") {
  auto &nodes = fixture.run_ctx.nodes;
  auto root = fixture.build(fixture.root);
  auto doomed = root.branch("doomed");
  const NodeId doomedId = doomed.id();
  auto branch = root.branch("host");
  auto worker = branch.emplace<Worker>("worker");
  Worker *object = worker.get();
  bool retired = false;
  bool sameObject = false;
  worker.service(
      [&, object](Worker &host, const std::function<void()> &idle) {
        sameObject = &host == object;
        nodes.ops.retireBranch(doomedId);
        while (!host.stop) {
          idle();
          if (!nodes.registry.get(doomedId)) {
            retired = true;
            host.requestStop();
          }
        }
      },
      &Worker::requestStop);

  auto *service = onlyService(fixture, branch.id());
  REQUIRE(service != nullptr);
  service->enter(nodes.ops);
  REQUIRE(sameObject);
  REQUIRE(retired);
}

TEST(Service_RetirementStopsAndWaitsBeforeDestroy, RuntimeFixture,
     "Retirement ветки останавливает сервис и уничтожает объект после выхода "
     "из run.") {
  Worker::destroyed = 0;
  auto &nodes = fixture.run_ctx.nodes;
  auto branch = fixture.build(fixture.root).branch("sim");
  auto worker = branch.emplace<Worker>("worker");
  worker.service(&Worker::run, &Worker::requestStop);
  auto consumer = branch.emplace<Consumer>("consumer", worker);

  auto *service = onlyService(fixture, branch.id());
  service->start();
  REQUIRE(eventually([&] { return worker->steps > 0; }));

  nodes.ops.retireBranch(worker.id());
  REQUIRE(worker->stop);
  REQUIRE(nodes.registry.require(consumer.id()).state == NodeState::Retiring);
  REQUIRE(eventually([&] {
    nodes.ops.collectRetired();
    return Worker::destroyed == 1;
  }));
  REQUIRE(!nodes.registry.get(consumer.id()));
}

TEST(Service_RollbackStopsServiceThatNeverStarted, RuntimeFixture,
     "Откат композиции уничтожает незапущенный сервис без ожидания.") {
  Worker::destroyed = 0;
  auto &nodes = fixture.run_ctx.nodes;
  const auto type = fixture.run_ctx.blueprints.addComposition(
      "ServiceRollback", +[](NodeBuild root) {
        auto worker = root.emplace<Worker>("worker");
        worker.service(&Worker::run, &Worker::requestStop);
        throw std::runtime_error("composition failed");
      });
  bool failed = false;
  try {
    nodes.builder.add(fixture.root, type);
  } catch (const std::runtime_error &) {
    failed = true;
  }
  REQUIRE(failed);
  REQUIRE(Worker::destroyed == 1);
  REQUIRE(nodes.registry.children(fixture.root).empty());
}

TEST(Service_HostRetiresItsOwnObjectAfterRunReturns, RuntimeFixture) {
  auto &nodes = fixture.run_ctx.nodes;
  auto worker = fixture.build(fixture.root).emplace<Worker>("host");
  const auto id = worker.id();
  bool aliveDuringRun = false;
  worker.service(
      [&](Worker &, const std::function<void()> &idle) {
        nodes.ops.retireBranch(id);
        idle();
        aliveDuringRun =
            nodes.registry.get(id) && nodes.ops.service(id)->running();
      },
      &Worker::requestStop);
  nodes.ops.service(id)->enter(nodes.ops);
  REQUIRE(aliveDuringRun);
  nodes.ops.maintain();
  REQUIRE(!nodes.registry.get(id));
}

TEST(Service_RejectsDuplicateWithoutStoppingExistingObject, RuntimeFixture) {
  auto worker = fixture.build(fixture.root).emplace<Worker>("worker");
  worker.service(&Worker::run, &Worker::requestStop);
  bool rejected = false;
  try {
    worker.service(&Worker::run, &Worker::requestStop);
  } catch (const ExceptionBase &) {
    rejected = true;
  }
  REQUIRE(rejected);
  REQUIRE(!worker->stop);
  REQUIRE(fixture.run_ctx.nodes.registry.children(worker.id()).empty());
}

TEST(Service_PreservesObjectLifecycleHooks, RuntimeFixture) {
  auto &nodes = fixture.run_ctx.nodes;
  auto worker = fixture.build(fixture.root).emplace<Worker>("worker");
  const auto id = worker.id();
  bool retired = false, ready = false;
  worker.onRetire([&](Worker &) { retired = true; });
  worker.readyToDestroy([&](const Worker &) { return ready; });
  worker.service(&Worker::run, &Worker::requestStop);
  nodes.ops.retireBranch(id);
  nodes.ops.maintain();
  REQUIRE(retired && worker->stop);
  REQUIRE(nodes.registry.get(id));
  ready = true;
  nodes.ops.maintain();
  REQUIRE(!nodes.registry.get(id));
}

namespace {
// Stops reaching its idle checkpoint while `pause` is set; throws when `fail`
// is set.
struct Beating {
  std::atomic<bool> stop{false}, pause{false}, fail{false};
  void run(const std::function<void()> &idle) {
    while (!stop) {
      if (fail)
        throw std::runtime_error("broken input");
      if (!pause)
        idle();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  void requestStop() { stop = true; }
};

// An ordinary class with a status of its own, written from its thread.
struct Link {
  Status status;
};
} // namespace

TEST(Service_StatusFollowsRun, RuntimeFixture,
     "Статус сервиса ведёт ядро: ready, пока run работает, left после штатного "
     "выхода.") {
  auto beating = fixture.build(fixture.root).emplace<Beating>("loop");
  beating.service(&Beating::run, &Beating::requestStop);
  auto &ops = fixture.run_ctx.nodes.ops;
  auto *service = ops.service(beating.id());
  service->start();
  REQUIRE(ops.status(beating.id())->read().state == Status::State::Ready);
  service->stop();
  REQUIRE(ops.status(beating.id())->read().state == Status::State::Left);
}

TEST(Service_ExceptionFailsTheServiceOnly, RuntimeFixture,
     "Исключение из run останавливает сервис со статусом failed и текстом, "
     "процесс продолжает работу.") {
  auto beating = fixture.build(fixture.root).emplace<Beating>("loop");
  beating.service(&Beating::run, &Beating::requestStop);
  auto &ops = fixture.run_ctx.nodes.ops;
  auto *service = ops.service(beating.id());
  service->start();
  beating->fail = true;
  REQUIRE(eventually([&] { return !service->running(); }));
  const auto status = ops.status(beating.id())->read();
  REQUIRE(status.state == Status::State::Failed);
  REQUIRE(status.detail == "broken input");
}

TEST(Service_StallsWithoutIdleAndRecovers, RuntimeFixture,
     "Сервис, переставший доходить до idle дольше порога, — stalled; следующий "
     "idle возвращает ready.") {
  auto beating = fixture.build(fixture.root).emplace<Beating>("loop");
  beating.service(&Beating::run, &Beating::requestStop);
  auto &ops = fixture.run_ctx.nodes.ops;
  ops.setStallTimeout(std::chrono::milliseconds(20));
  auto *service = ops.service(beating.id());
  service->start();
  REQUIRE(eventually([&] { return service->beats(); }));
  beating->pause = true;
  REQUIRE(eventually([&] {
    ops.maintain();
    return ops.status(beating.id())->read().state == Status::State::Stalled;
  }));
  beating->pause = false;
  REQUIRE(eventually([&] {
    return ops.status(beating.id())->read().state == Status::State::Ready;
  }));
  service->stop();
}

TEST(Status_ObserversSeeChangesNotTouches, RuntimeFixture,
     "Статус объекта пишется из чужого потока; StatusView читает снимок, "
     "наблюдатель вызывается в maintain раз на смену состояния, не на touch.") {
  auto link = fixture.build(fixture.root).emplace<Link>("link");
  link.status(link->status);
  auto &ops = fixture.run_ctx.nodes.ops;
  std::vector<Status::State> seen;
  const auto token =
      ops.observeStatus([&](NodeId id, const Status::Snapshot &status) {
        if (id == link.id())
          seen.push_back(status.state);
      });
  std::thread writer([&] {
    link->status.set(Status::State::Connecting);
    for (int i = 0; i < 100; ++i)
      link->status.touch(std::chrono::microseconds(16));
  });
  writer.join();
  ops.maintain();
  ops.maintain();
  link->status.set(Status::State::Lost, "silent");
  ops.maintain();
  ops.unobserveStatus(token);
  REQUIRE(
      (seen == std::vector{Status::State::Connecting, Status::State::Lost}));

  const auto statuses = fixture.build(fixture.root).statuses();
  const auto shown = statuses.status(link.id());
  REQUIRE((shown && shown->state == Status::State::Lost &&
           shown->detail == "silent"));
  REQUIRE(!statuses.status(fixture.root));
}

TEST(Service_LaunchModeInDeclaration, RuntimeFixture,
     "service по умолчанию объявляет Worker, а ServiceLaunch::Host сохраняется "
     "в ServiceAPI::launch.") {
  auto worker = fixture.build(fixture.root).emplace<Beating>("worker");
  worker.service(&Beating::run, &Beating::requestStop);
  auto host = fixture.build(fixture.root).emplace<Beating>("host");
  host.service(&Beating::run, &Beating::requestStop, ServiceLaunch::Host);

  auto &ops = fixture.run_ctx.nodes.ops;
  REQUIRE(ops.service(worker.id())->launch() == ServiceLaunch::Worker);
  REQUIRE(ops.service(host.id())->launch() == ServiceLaunch::Host);
}

} // namespace Lattice
