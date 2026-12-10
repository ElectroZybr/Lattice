#pragma once

#include <atomic>
#include <cstdint>

namespace Lattice {

/**
 * Lightweight thread-safe change counter for background/worker state.
 *
 * Plain classes embed a Revision and call bump() when derived/read-only state
 * changes; composition binds it with ParamBuild::watch() so maintain() notices
 * changes without linking the runtime.
 */
class Revision {
public:
  void bump() noexcept { value_.fetch_add(1, std::memory_order_release); }
  uint64_t read() const noexcept {
    return value_.load(std::memory_order_acquire);
  }

private:
  std::atomic<uint64_t> value_{0};
};

} // namespace Lattice
