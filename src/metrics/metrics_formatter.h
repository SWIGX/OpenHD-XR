#pragma once

#include <chrono>
#include <cstdio>

#include "metrics/metrics_engine.h"
#include "metrics/ui_metrics_buffer.h"

namespace gargoyle::metrics {

class MetricsFormatter {
 public:
  static void format(UIMetricsBuffer& dest,
                     Snapshot const& snapshot,
                     MetricsEngine const& engine,
                     float const* net_history_data,
                     std::size_t net_history_capacity) noexcept {
    dest.snapshot = snapshot;
    dest.is_valid = true;

    auto const& latency = snapshot.frame_latency;
    auto const& net = snapshot.video_net;
    double const video_fps = latency.presented_fps.value_or(0.0);

    // 1. Group 1: Video Pipeline Stats
    std::snprintf(dest.video_line1.data(),
                  dest.video_line1.size(),
                  "FPS: %.1f | DECODED: %llu | OVERWRITES: %llu",
                  video_fps,
                  snapshot.video.decoder.decoded_frames,
                  snapshot.video.decoder.frame_overwrites);

    std::snprintf(dest.video_line2.data(),
                  dest.video_line2.size(),
                  "SUBMITS: OK: %llu | DROPS/ERR: %llu",
                  snapshot.video.decoder.submit_accepted,
                  snapshot.video.decoder.submit_full + snapshot.video.decoder.submit_failures +
                      snapshot.video.decoder.decode_failures);

    std::snprintf(dest.video_line3.data(),
                  dest.video_line3.size(),
                  "LATENCY: MEAN: %.1fms | p95: %.1fms | p99: %.1fms",
                  latency.pipeline.mean_ms,
                  latency.pipeline.p95_ms,
                  latency.pipeline.p99_ms);

    // 2. Group 2: Network & Link Stats
    std::snprintf(dest.net_line1.data(), dest.net_line1.size(),
                  "VIDEO: %.0f Kbps | IN: %.0f pkt/s",
                  net.mbps * 1000.0,
                  net.packets_per_second);

    std::snprintf(dest.net_line2.data(),
                  dest.net_line2.size(),
                  "RTP STREAM: GAPS: %llu | DROPS: %llu",
                  snapshot.video.stream.rtp_sequence_gaps,
                  snapshot.video.stream.depayload_drops);

    std::snprintf(dest.net_line3.data(), dest.net_line3.size(),
                  "MAVLINK: %.1f Kbps | IN: %llu | ERR: %llu",
                  snapshot.mavlink_net.mbps * 1000.0,
                  snapshot.mavlink_network.packets,
                  snapshot.mavlink_network.errors);

    // 3. Group 3: Pipeline Stages
    if (!latency.latest_stage_durations.has_value()) {
      std::snprintf(dest.stage_line1.data(), dest.stage_line1.size(), "STAGE: WAITING FOR COMPLETE FRAME...");
      dest.stage_line2[0] = '\0';
      dest.stage_line3[0] = '\0';
    } else {
      auto const& d = *latency.latest_stage_durations;

      std::snprintf(dest.stage_line1.data(),
                    dest.stage_line1.size(),
                    "NET: RX=%.2fms -> DEP=%.2fms -> SUB=%.2fms",
                    d.packet_receive_ms,
                    d.depayload_ms,
                    d.decoder_submit_ms);

      std::snprintf(dest.stage_line2.data(),
                    dest.stage_line2.size(),
                    "DEC: QUE=%.2fms -> DEC=%.2fms -> OUT=%.2fms",
                    d.decoder_queue_ms + d.decoder_start_ms,
                    d.decode_ms,
                    d.decoder_output_ms);

      std::snprintf(dest.stage_line3.data(),
                    dest.stage_line3.size(),
                    "REN: Q=%.2f BLT=%.2f CMP=%.2f VR=%.2f | G=%.2f/%.2f/%.2f",
                    d.render_queue_ms,
                    d.blt_ms,
                    d.compose_ms,
                    d.present_ms,
                    d.d3d_copy_gpu_ms,
                    d.d3d_blt_gpu_ms,
                    d.gl_draw_gpu_ms);
    }

    // 4. Fill raw histories for graphs (graphics panel handles dynamic scaling)
    dest.latency_bar_count = 0;
    dest.net_bar_count = 0;

    // A. Latency Graph (raw milliseconds)
    auto const& aggregator = engine.aggregator();
    auto const now = base::now();
    std::size_t lat_added = 0;
    std::size_t const total_samples = aggregator.count();

    std::size_t start_offset = 0;
    if (total_samples > kHUDGraphMaxBars) {
      start_offset = total_samples - kHUDGraphMaxBars;
    }

    for (std::size_t offset = start_offset; offset < total_samples; ++offset) {
      if (lat_added >= kHUDGraphMaxBars) {
        break;
      }
      auto const* sample = aggregator.sample_at_offset(offset);
      if (!sample || sample->presented_at == base::TimePoint{}) {
        continue;
      }

      auto const age = now - sample->presented_at;
      if (age >= std::chrono::milliseconds{0} && age <= std::chrono::seconds{2}) {
        dest.latency_history_ms[lat_added] = static_cast<float>(sample->durations.pipeline_ms);
        ++lat_added;
      }
    }
    dest.latency_bar_count = lat_added;

    // B. Network Kbps Graph (raw Kbps)
    // Extract exactly the latest kHUDGraphMaxBars elements from the scheduler's history
    std::size_t net_added = 0;
    std::size_t const start_idx =
        (net_history_capacity > kHUDGraphMaxBars) ? (net_history_capacity - kHUDGraphMaxBars) : 0;

    for (std::size_t idx = start_idx; idx < net_history_capacity; ++idx) {
      if (net_added >= kHUDGraphMaxBars) {
        break;
      }
      dest.net_history_kbps[net_added] = net_history_data[idx];
      ++net_added;
    }
    dest.net_bar_count = net_added;
  }
};

}  // namespace gargoyle::metrics
