#pragma once

#include <cstdint>

#include "base/clock.h"
#include "metrics/domain/net.h"
#include "metrics/domain/video.h"
#include "net/snapshot.h"
#include "render/snapshot.h"
#include "video/snapshot.h"

namespace gargoyle::metrics {

// Metrics-thread batch consumed by logger, rate calculators, and HUD model.
// Owner-specific sampled state remains nested under its owning namespace.
struct Snapshot {
  std::uint64_t sequence = 0;
  base::TimePoint collect_begin{};
  base::TimePoint collect_end{};
  double interval_seconds = 0.0;
  NetworkRates video_net{};
  NetworkRates mavlink_net{};
  video::MetricsSnapshot video{};
  net::MetricsSnapshot mavlink_network{};
  render::MetricsSnapshot render{};
  FrameLatencySummary frame_latency{};
};

}  // namespace gargoyle::metrics
