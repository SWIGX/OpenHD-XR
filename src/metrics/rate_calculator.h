#pragma once

#include <chrono>

#include "metrics/domain/net.h"
#include "metrics/snapshot.h"

namespace gargoyle::metrics {

class RateCalculator {
 public:
  explicit RateCalculator(std::chrono::milliseconds minimum_interval = {}) noexcept
      : minimum_interval_{minimum_interval} {}

  [[nodiscard]] Snapshot build(Snapshot current) noexcept {
    if (!initialized_) {
      last_timestamp_ = current.collect_begin;
      last_video_network_ = current.video.network;
      last_mavlink_network_ = current.mavlink_network;
      initialized_ = true;
      current.interval_seconds = 0.0;
      current.video_net = {};
      current.mavlink_net = {};
      return current;
    }

    auto const elapsed = current.collect_begin - last_timestamp_;
    double const dt_s = std::chrono::duration<double>(elapsed).count();

    if (dt_s <= 0.0 || (minimum_interval_.count() > 0 && elapsed < minimum_interval_)) {
      current.interval_seconds = last_interval_seconds_;
      current.video_net = last_video_rates_;
      current.mavlink_net = last_mavlink_rates_;
      return current;
    }

    current.interval_seconds = dt_s > 0.0 ? dt_s : 0.0;
    current.video_net = compute_rates(current.video.network, last_video_network_, current.interval_seconds);
    current.mavlink_net = compute_rates(current.mavlink_network, last_mavlink_network_, current.interval_seconds);

    last_timestamp_ = current.collect_begin;
    last_video_network_ = current.video.network;
    last_mavlink_network_ = current.mavlink_network;
    last_video_rates_ = current.video_net;
    last_mavlink_rates_ = current.mavlink_net;
    last_interval_seconds_ = current.interval_seconds;
    return current;
  }

 private:
  bool initialized_ = false;
  base::TimePoint last_timestamp_{};
  std::chrono::milliseconds minimum_interval_{};
  net::MetricsSnapshot last_video_network_{};
  net::MetricsSnapshot last_mavlink_network_{};
  NetworkRates last_video_rates_{};
  NetworkRates last_mavlink_rates_{};
  double last_interval_seconds_ = 0.0;
};

}  // namespace gargoyle::metrics
