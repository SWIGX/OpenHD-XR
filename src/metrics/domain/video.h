#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <optional>

#include "base/clock.h"
#include "metrics/duration_histogram.h"
#include "video/frame_trace.h"

namespace gargoyle::metrics {

inline constexpr std::size_t kFrameLatencyWindowCapacity = 1024;

struct FrameStageDurationsMs {
  double packet_receive_ms = 0.0;
  double depayload_ms = 0.0;
  double decoder_submit_ms = 0.0;
  double decoder_queue_ms = 0.0;
  double decoder_start_ms = 0.0;
  double decode_ms = 0.0;
  double decoder_output_ms = 0.0;
  double render_queue_ms = 0.0;
  double blt_ms = 0.0;
  double compose_ms = 0.0;
  double render_ms = 0.0;
  double present_ms = 0.0;
  double pipeline_ms = 0.0;
  double d3d_copy_gpu_ms = 0.0;
  double d3d_blt_gpu_ms = 0.0;
  double gl_draw_gpu_ms = 0.0;
};

[[nodiscard]] inline double ms_between(base::TimePoint a, base::TimePoint b) noexcept {
  return std::chrono::duration<double, std::milli>(b - a).count();
}

[[nodiscard]] inline FrameStageDurationsMs frame_stage_durations_ms(video::FrameTrace const& sample) noexcept {
  auto const& s = sample.stamps;
  return FrameStageDurationsMs{
      .packet_receive_ms = ms_between(s.first_packet_receive, s.last_packet_receive),
      .depayload_ms = ms_between(s.last_packet_receive, s.access_unit_ready),
      .decoder_submit_ms = ms_between(s.access_unit_ready, s.decoder_enqueue),
      .decoder_queue_ms = ms_between(s.decoder_enqueue, s.decoder_dequeue),
      .decoder_start_ms = ms_between(s.decoder_dequeue, s.decode_begin),
      .decode_ms = ms_between(s.decode_begin, s.decode_end),
      .decoder_output_ms = ms_between(s.decode_end, s.decoder_output),
      .render_queue_ms = ms_between(s.decoder_output, s.render_begin),
      .blt_ms = ms_between(s.render_begin, s.blt_queued),
      // CPU time from "D3D copy/BLT enqueued" to "all per-frame CPU work
      // committed for the compositor" (XR layer build / flat GL draws). Includes
      // the GL quad draw enqueue, HUD draw enqueue, and any XR swapchain
      // acquire/wait/release CPU time on the XR path.
      .compose_ms = ms_between(s.blt_queued, s.render_submit),
      .render_ms = ms_between(s.render_begin, s.render_submit),
      .present_ms = ms_between(s.render_submit, s.present_returned),
      .pipeline_ms = ms_between(s.first_packet_receive, s.present_returned),
      .d3d_copy_gpu_ms = s.d3d_copy_gpu_ms,
      .d3d_blt_gpu_ms = s.d3d_blt_gpu_ms,
      .gl_draw_gpu_ms = s.gl_draw_gpu_ms,
  };
}

struct FrameLatencySummary {
  std::size_t samples = 0;
  std::uint64_t dropped_traces = 0;
  std::optional<std::uint64_t> latest_frame_id{};
  std::optional<std::uint32_t> latest_rtp_timestamp{};
  std::optional<FrameStageDurationsMs> latest_stage_durations{};
  DurationSummary packet_receive{};
  DurationSummary depayload{};
  DurationSummary decoder_submit{};
  DurationSummary decoder_queue{};
  DurationSummary decoder_start{};
  DurationSummary decode{};
  DurationSummary decoder_output{};
  DurationSummary render_queue{};
  DurationSummary blt{};
  DurationSummary compose{};
  DurationSummary render{};
  DurationSummary present{};
  DurationSummary pipeline{};
  DurationSummary d3d_copy_gpu{};
  DurationSummary d3d_blt_gpu{};
  DurationSummary gl_draw_gpu{};
  std::optional<double> presented_fps{};
  std::optional<double> latest_trace_age_ms{};
  bool stale = false;
};

// Metrics-thread aggregation of presented frame traces into multi-resolution summaries.
class FrameLatencyAggregator {
 public:
  struct RecordedSample {
    std::uint64_t frame_id = 0;
    std::uint32_t rtp_timestamp = 0;
    base::TimePoint presented_at{};
    FrameStageDurationsMs durations{};
  };

  FrameLatencyAggregator() = default;

  void record(video::FrameTrace const& sample) noexcept {
    if (!complete_stamps(sample.stamps)) {
      return;
    }

    samples_[write_index_] = RecordedSample{
        .frame_id = sample.frame_id,
        .rtp_timestamp = sample.rtp_timestamp,
        .presented_at = sample.stamps.present_returned,
        .durations = frame_stage_durations_ms(sample),
    };
    write_index_ = (write_index_ + 1U) % kFrameLatencyWindowCapacity;
    count_ = std::min(count_ + 1U, kFrameLatencyWindowCapacity);
    latest_seen_ = samples_[(write_index_ + kFrameLatencyWindowCapacity - 1U) % kFrameLatencyWindowCapacity];
  }

  [[nodiscard]] FrameLatencySummary summary(base::TimePoint now,
                                            std::chrono::milliseconds window,
                                            std::uint64_t dropped_traces = 0) const noexcept {
    FrameLatencySummary out{};
    out.dropped_traces = dropped_traces;
    base::TimePoint latest_in_window{};
    base::TimePoint earliest_in_window{};

    packet_receive_hist_.clear();
    depayload_hist_.clear();
    decoder_submit_hist_.clear();
    decoder_queue_hist_.clear();
    decoder_start_hist_.clear();
    decode_hist_.clear();
    decoder_output_hist_.clear();
    render_queue_hist_.clear();
    blt_hist_.clear();
    compose_hist_.clear();
    render_hist_.clear();
    present_hist_.clear();
    pipeline_hist_.clear();
    d3d_copy_gpu_hist_.clear();
    d3d_blt_gpu_hist_.clear();
    gl_draw_gpu_hist_.clear();

    for (std::size_t i = 0; i < count_; ++i) {
      auto const& sample = samples_[i];
      auto const presented = sample.presented_at;
      if (presented == base::TimePoint{}) {
        continue;
      }

      auto const age = now - presented;
      if (age < std::chrono::milliseconds{0} || age > window) {
        continue;
      }

      ++out.samples;
      if (earliest_in_window == base::TimePoint{} || presented < earliest_in_window) {
        earliest_in_window = presented;
      }
      if (presented >= latest_in_window) {
        latest_in_window = presented;
        out.latest_frame_id = sample.frame_id;
        out.latest_rtp_timestamp = sample.rtp_timestamp;
        out.latest_stage_durations = sample.durations;
      }

      packet_receive_hist_.record(sample.durations.packet_receive_ms);
      depayload_hist_.record(sample.durations.depayload_ms);
      decoder_submit_hist_.record(sample.durations.decoder_submit_ms);
      decoder_queue_hist_.record(sample.durations.decoder_queue_ms);
      decoder_start_hist_.record(sample.durations.decoder_start_ms);
      decode_hist_.record(sample.durations.decode_ms);
      decoder_output_hist_.record(sample.durations.decoder_output_ms);
      render_queue_hist_.record(sample.durations.render_queue_ms);
      blt_hist_.record(sample.durations.blt_ms);
      compose_hist_.record(sample.durations.compose_ms);
      render_hist_.record(sample.durations.render_ms);
      present_hist_.record(sample.durations.present_ms);
      pipeline_hist_.record(sample.durations.pipeline_ms);
      d3d_copy_gpu_hist_.record(sample.durations.d3d_copy_gpu_ms);
      d3d_blt_gpu_hist_.record(sample.durations.d3d_blt_gpu_ms);
      gl_draw_gpu_hist_.record(sample.durations.gl_draw_gpu_ms);
    }

    out.packet_receive = packet_receive_hist_.summary();
    out.depayload = depayload_hist_.summary();
    out.decoder_submit = decoder_submit_hist_.summary();
    out.decoder_queue = decoder_queue_hist_.summary();
    out.decoder_start = decoder_start_hist_.summary();
    out.decode = decode_hist_.summary();
    out.decoder_output = decoder_output_hist_.summary();
    out.render_queue = render_queue_hist_.summary();
    out.blt = blt_hist_.summary();
    out.compose = compose_hist_.summary();
    out.render = render_hist_.summary();
    out.present = present_hist_.summary();
    out.pipeline = pipeline_hist_.summary();
    out.d3d_copy_gpu = d3d_copy_gpu_hist_.summary();
    out.d3d_blt_gpu = d3d_blt_gpu_hist_.summary();
    out.gl_draw_gpu = gl_draw_gpu_hist_.summary();

    if (out.samples >= 2 && latest_in_window > earliest_in_window) {
      double const span_s = std::chrono::duration<double>(latest_in_window - earliest_in_window).count();
      if (span_s > 0.0) {
        out.presented_fps = static_cast<double>(out.samples - 1U) / span_s;
      }
    }

    if (latest_seen_.has_value()) {
      auto const latest_age = now - latest_seen_->presented_at;
      out.latest_trace_age_ms = std::chrono::duration<double, std::milli>(latest_age).count();
      out.stale = out.samples == 0;
    }

    return out;
  }

  [[nodiscard]] RecordedSample const* sample_at_offset(std::size_t offset) const noexcept {
    if (offset >= count_) {
      return nullptr;
    }
    // Return chronologically oldest first (offset=0 is the oldest, offset=count_-1 is the newest)
    std::size_t const index =
        (write_index_ + kFrameLatencyWindowCapacity - count_ + offset) % kFrameLatencyWindowCapacity;
    return &samples_[index];
  }

  [[nodiscard]] std::size_t count() const noexcept {
    return count_;
  }

 private:
  static bool complete_stamps(video::FrameTimestamps const& s) noexcept {
    return s.first_packet_receive != base::TimePoint{} && s.last_packet_receive != base::TimePoint{} &&
           s.access_unit_ready != base::TimePoint{} && s.decoder_enqueue != base::TimePoint{} &&
           s.decoder_dequeue != base::TimePoint{} && s.decode_begin != base::TimePoint{} &&
           s.decode_end != base::TimePoint{} && s.decoder_output != base::TimePoint{} &&
           s.render_begin != base::TimePoint{} && s.blt_queued != base::TimePoint{} &&
           s.render_submit != base::TimePoint{} && s.present_returned != base::TimePoint{};
  }

  std::array<RecordedSample, kFrameLatencyWindowCapacity> samples_{};
  std::size_t write_index_ = 0;
  std::size_t count_ = 0;
  std::optional<RecordedSample> latest_seen_;

  mutable DurationHistogram packet_receive_hist_;
  mutable DurationHistogram depayload_hist_;
  mutable DurationHistogram decoder_submit_hist_;
  mutable DurationHistogram decoder_queue_hist_;
  mutable DurationHistogram decoder_start_hist_;
  mutable DurationHistogram decode_hist_;
  mutable DurationHistogram decoder_output_hist_;
  mutable DurationHistogram render_queue_hist_;
  mutable DurationHistogram blt_hist_;
  mutable DurationHistogram compose_hist_;
  mutable DurationHistogram render_hist_;
  mutable DurationHistogram present_hist_;
  mutable DurationHistogram pipeline_hist_;
  mutable DurationHistogram d3d_copy_gpu_hist_;
  mutable DurationHistogram d3d_blt_gpu_hist_;
  mutable DurationHistogram gl_draw_gpu_hist_;
};

}  // namespace gargoyle::metrics
