#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

namespace Lattice {

/// A unit of work run by a pipeline: a stage, or a pipeline itself, so
/// pipelines nest.
struct PipelineAPI {
  virtual ~PipelineAPI() = default;
  virtual void run() = 0;
};

/// Runs its stages in order. Composition assigns them from the tree
/// (configurePipelines): the children of the pipeline's node, in their order.
/// The set may be replaced while another thread runs the pipeline; the setter
/// waits for the run to finish.
class Pipeline final : public PipelineAPI {
public:
  void setStages(std::vector<PipelineAPI *> stages) {
    std::lock_guard lock(mutex_);
    stages_ = std::move(stages);
  }

  uint64_t addAfterRun(std::function<void()> hook) {
    std::lock_guard lock(afterRunMutex_);
    const uint64_t token = nextAfterRunToken_++;
    afterRun_.emplace_back(token, std::move(hook));
    return token;
  }

  void removeAfterRun(uint64_t token) {
    std::lock_guard lock(afterRunMutex_);
    std::erase_if(afterRun_,
                  [token](const auto &entry) { return entry.first == token; });
  }

  void run() override {
    {
      std::lock_guard lock(mutex_);
      for (PipelineAPI *stage : stages_)
        stage->run();
    }
    std::vector<std::function<void()>> hooks;
    {
      std::lock_guard lock(afterRunMutex_);
      if (afterRun_.empty()) [[likely]]
        return;
      hooks.reserve(afterRun_.size());
      for (const auto &[token, hook] : afterRun_)
        hooks.push_back(hook);
    }
    for (const auto &hook : hooks)
      hook();
  }

  size_t size() const {
    std::lock_guard lock(mutex_);
    return stages_.size();
  }

private:
  mutable std::mutex mutex_;
  std::vector<PipelineAPI *> stages_;
  mutable std::mutex afterRunMutex_;
  std::vector<std::pair<uint64_t, std::function<void()>>> afterRun_;
  uint64_t nextAfterRunToken_ = 1;
};

/// A method of an ordinary object as a stage: the object knows nothing of
/// pipelines.
template <class T> class CallStage final : public PipelineAPI {
public:
  CallStage(T &target, void (T::*method)())
      : target_(target), method_(method) {}

  void run() override { (target_.*method_)(); }

private:
  T &target_;
  void (T::*method_)();
};

} // namespace Lattice
