#pragma once

#include "metrics/domain/video.h"
#include "metrics/snapshot.h"
#include "video/frame_trace.h"

namespace gargoyle::metrics {

class MetricsEngine {
 public:
  MetricsEngine() = default;

  void record_frame_trace(video::FrameTrace const& trace) noexcept {
    frame_latency_.record(trace);
  }

  [[nodiscard]] FrameLatencyAggregator const& aggregator() const noexcept {
    return frame_latency_;
  }

  [[nodiscard]] Snapshot process(video::MetricsSnapshot const& video_raw,
                                 net::MetricsSnapshot const& mavlink_raw,
                                 render::MetricsSnapshot const& render_raw,
                                 std::uint64_t sequence,
                                 std::chrono::milliseconds latency_window,
                                 std::uint64_t dropped_traces) noexcept {
    Snapshot snapshot{};
    snapshot.sequence = sequence;
    snapshot.collect_begin = base::now();
    snapshot.video = video_raw;
    snapshot.mavlink_network = mavlink_raw;
    snapshot.render = render_raw;
    snapshot.collect_end = base::now();

    // Runs HdrHistogram calculations using persistent class histograms (Zero-alloc!)
    snapshot.frame_latency = frame_latency_.summary(snapshot.collect_begin, latency_window, dropped_traces);

    return snapshot;
  }

 private:
  FrameLatencyAggregator frame_latency_;
};

}  // namespace gargoyle::metrics
