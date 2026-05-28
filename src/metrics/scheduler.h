#pragma once

#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "hud/metrics_panel_model.h"
#include "metrics/constants.h"
#include "metrics/metrics_engine.h"
#include "metrics/metrics_formatter.h"
#include "metrics/rate_calculator.h"
#include "metrics/snapshot_logger.h"
#include "metrics/ui_metrics_buffer.h"

namespace gargoyle::metrics {

struct ScheduleConfig {
  std::chrono::milliseconds drain_interval{std::chrono::milliseconds{8}};
  std::chrono::milliseconds log_interval{std::chrono::seconds{1}};
  std::chrono::milliseconds metrics_panel_interval{std::chrono::milliseconds{8}};
  std::chrono::milliseconds metrics_panel_rate_interval{std::chrono::milliseconds{500}};
  std::chrono::milliseconds log_latency_window{std::chrono::seconds{5}};
  std::chrono::milliseconds metrics_panel_latency_window{std::chrono::milliseconds{250}};
  bool log_enabled = true;
  bool metrics_panel_enabled = false;
};

template <class MavPipeline, class VideoPipeline, class Renderer>
class Scheduler {
 public:
  Scheduler(MavPipeline const& mavlink_pipeline,
            VideoPipeline const& video_pipeline,
            Renderer const& renderer,
            SampleChannel<video::FrameTrace, kFrameTraceSampleCapacity>& frame_sample_channel,
            hud::MetricsPanelModel& metrics_panel,
            ScheduleConfig config = {})
      : mavlink_pipeline_{mavlink_pipeline},
        video_pipeline_{video_pipeline},
        renderer_{renderer},
        samples_{frame_sample_channel},
        metrics_panel_{metrics_panel},
        config_{config},
        log_rates_{config.log_interval},
        metrics_panel_rates_{config.metrics_panel_rate_interval} {
    auto const start = base::now();
    next_drain_ = start + config_.drain_interval;
    next_log_ = start + config_.log_interval;
    next_metrics_panel_ = start + config_.metrics_panel_interval;
  }

  ~Scheduler() {
    stop();
  }

  void start() {
    std::lock_guard lock{mutex_};
    if (!thread_.joinable()) {
      thread_ = std::jthread{[this](std::stop_token st) { run_loop(std::move(st)); }};
    }
  }

  void stop() noexcept {
    thread_.request_stop();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  void advance_next_run(base::TimePoint& next, base::TimePoint now, std::chrono::milliseconds interval) noexcept {
    if (interval.count() <= 0) {
      next = now;
      return;
    }
    do {
      next += interval;
    } while (next <= now);
  }

 private:
  void run_loop(std::stop_token stop_token) {
    while (!stop_token.stop_requested()) {
      auto const next_wake = next_due();
      {
        std::unique_lock lock{mutex_};
        wake_.wait_until(lock, stop_token, next_wake, [] { return false; });
      }
      if (stop_token.stop_requested()) {
        break;
      }
      tick();
    }
  }

  [[nodiscard]] base::TimePoint next_due() const noexcept {
    auto next = base::now() + std::chrono::milliseconds{500};

    if (config_.log_enabled && next_log_ < next) {
      next = next_log_;
    }

    if (config_.metrics_panel_enabled && next_metrics_panel_ < next) {
      next = next_metrics_panel_;
    }

    return next;
  }

  void drain_samples() noexcept {
    auto const record = [this](video::FrameTrace const& sample) noexcept { engine_.record_frame_trace(sample); };
    samples_.drain(record);
  }

  [[nodiscard]] Snapshot collect_raw_snapshot() noexcept {
    return engine_.process(video_pipeline_.snapshot(),
                           mavlink_pipeline_.snapshot(),
                           renderer_.snapshot(),
                           next_sequence_++,
                           config_.metrics_panel_latency_window,
                           samples_.dropped_samples());
  }

  void tick() noexcept {
    auto const now = base::now();

    bool const drain_due = (config_.log_enabled || config_.metrics_panel_enabled) && now >= next_drain_;
    bool const log_due = config_.log_enabled && now >= next_log_;
    bool const metrics_panel_due = config_.metrics_panel_enabled && now >= next_metrics_panel_;

    if (!drain_due && !log_due && !metrics_panel_due) {
      return;
    }

    if (drain_due) {
      drain_samples();
      advance_next_run(next_drain_, now, config_.drain_interval);
    }

    if (!log_due && !metrics_panel_due) {
      return;
    }

    auto const base_snapshot = collect_raw_snapshot();

    if (log_due) {
      auto snapshot = base_snapshot;
      snapshot.frame_latency = engine_.aggregator().summary(
          base_snapshot.collect_begin, config_.log_latency_window, samples_.dropped_samples());
      log_sink_.publish(log_rates_.build(snapshot));
      advance_next_run(next_log_, now, config_.log_interval);
    }

    if (metrics_panel_due) {
      auto snapshot = base_snapshot;
      snapshot.frame_latency = engine_.aggregator().summary(
          base_snapshot.collect_begin, config_.metrics_panel_latency_window, samples_.dropped_samples());

      auto const processed_snapshot = metrics_panel_rates_.build(snapshot);

      // Track Network history (updates every 250ms for a detailed 25-second link chart)
      if (now - last_net_history_update_ >= std::chrono::milliseconds{250}) {
        // Shift history left
        for (std::size_t idx = 1; idx < kNetworkHistoryCapacity; ++idx) {
          net_history_[idx - 1] = net_history_[idx];
        }
        net_history_[kNetworkHistoryCapacity - 1] = static_cast<float>(processed_snapshot.video_net.mbps * 1000.0);
        last_net_history_update_ = now;
      }

      // 1. Prepare read-optimized HUD structure on the background metrics thread
      UIMetricsBuffer ui_buffer{};
      MetricsFormatter::format(ui_buffer, processed_snapshot, engine_, net_history_.data(), kNetworkHistoryCapacity);

      // 2. Publishes the pre-calculated metrics buffer lock-free
      metrics_panel_.publish_buffer(ui_buffer);

      advance_next_run(next_metrics_panel_, now, config_.metrics_panel_interval);
    }
  }

  MavPipeline const& mavlink_pipeline_;
  VideoPipeline const& video_pipeline_;
  Renderer const& renderer_;
  SampleChannel<video::FrameTrace, kFrameTraceSampleCapacity>& samples_;
  hud::MetricsPanelModel& metrics_panel_;
  SnapshotLogger log_sink_;

  MetricsEngine engine_;
  std::uint64_t next_sequence_ = 1;

  ScheduleConfig config_;
  base::TimePoint next_drain_;
  base::TimePoint next_log_;
  base::TimePoint next_metrics_panel_;
  RateCalculator log_rates_;
  RateCalculator metrics_panel_rates_;

  static constexpr std::size_t kNetworkHistoryCapacity = 100;  // 25 seconds history at 250ms interval

  // Thread-local rolling network history buffer
  std::array<float, kNetworkHistoryCapacity> net_history_{};
  base::TimePoint last_net_history_update_{};

  std::mutex mutex_;
  std::condition_variable_any wake_;
  std::jthread thread_;
};

}  // namespace gargoyle::metrics
