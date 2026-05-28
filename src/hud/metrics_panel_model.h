#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "base/cache_isolated_atomic.h"
#include "metrics/ui_metrics_buffer.h"

namespace gargoyle::hud {

// UI model for the metrics HUD panel. The metrics thread publishes pre-formatted
// buffers lock-free; the render thread acquires the latest active buffer once per
// frame with zero math or copying overhead.
class MetricsPanelModel {
 public:
  MetricsPanelModel() {
    write_idx_.store(0, std::memory_order_relaxed);
    ready_idx_.store(1, std::memory_order_relaxed);
    free_idx_ = 2;
  }

  // Publishes a pre-calculated, pre-scaled metrics buffer.
  // Called by the background Metrics Scheduler thread (typically 30Hz or 120Hz).
  void publish_buffer(metrics::UIMetricsBuffer const& buffer) noexcept {
    int const current_write = write_idx_.load(std::memory_order_relaxed);
    buffers_[current_write] = buffer;

    // Make this buffer active for the HUD thread
    int const previous_ready = ready_idx_.exchange(current_write, std::memory_order_release);

    // The previous ready buffer becomes our new scratch write slot
    write_idx_.store(free_idx_, std::memory_order_relaxed);
    free_idx_ = previous_ready;
  }

  // No-op drain for backward compatibility in render loop
  void drain() noexcept {}

  // Acquires a pointer to the latest active pre-calculated buffer.
  // Called by the HUD Render Thread (typically 90Hz+).
  [[nodiscard]] metrics::UIMetricsBuffer const* acquire_latest() const noexcept {
    int const current_ready = ready_idx_.load(std::memory_order_acquire);
    if (!buffers_[current_ready].is_valid) {
      return nullptr;
    }
    return &buffers_[current_ready];
  }

  // Kept for interface backward compatibility: returns drops if any.
  [[nodiscard]] std::uint64_t dropped_snapshots() const noexcept {
    return counters_.dropped_snapshots.load();
  }

 private:
  // Triple-buffer slots
  std::array<metrics::UIMetricsBuffer, 3> buffers_{};

  std::atomic<int> write_idx_;
  std::atomic<int> ready_idx_;
  int free_idx_;

  struct Counters {
    base::CacheIsolatedAtomicU64 dropped_snapshots;
  };

  Counters counters_;
};

}  // namespace gargoyle::hud
