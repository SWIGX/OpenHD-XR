#include "metrics/snapshot_logger.h"

#include "base/log.h"
#include "net/snapshot.h"

namespace gargoyle::metrics {

void SnapshotLogger::publish(Snapshot const& snapshot) noexcept {
  auto const& [packets_per_second, kbps] = snapshot.video_net;
  auto const& mavlink_net = snapshot.mavlink_net;
  auto const& video = snapshot.video;

  auto const net_log = base::get_logger("net");
  auto const video_log = base::get_logger("video");
  auto const metrics_log = base::get_logger("metrics");

  SPDLOG_LOGGER_INFO(net_log,
                     "video={:.0f} pkt/s {:.0f} Kbps state={} errors={} | "
                     "mavlink={:.0f} pkt/s {:.0f} Kbps state={} errors={}",
                     packets_per_second,
                     kbps,
                     net::to_string(video.network.state),
                     video.network.errors,
                     mavlink_net.packets_per_second,
                     mavlink_net.kbps,
                     net::to_string(snapshot.mavlink_network.state),
                     snapshot.mavlink_network.errors);

  SPDLOG_LOGGER_INFO(video_log,
                     "pkts={} nals={} aus={} cfg={} submitted={} decoded={} "
                     "submit_full={} malformed_rtp={} malformed_payloads={} gaps={} "
                     "fragment_drops={} unsupported={} no_config={} au_pool_exhausted={} "
                     "au_overflow={} decode_failures={} "
                     "frame_overwrites={}",
                     video.stream.rtp_packets,
                     video.stream.nals_processed,
                     video.stream.access_units_emitted,
                     video.decoder.failed ? "failed" : (video.decoder.configured ? "ready" : "waiting"),
                     video.decoder.submit_accepted,
                     video.decoder.decoded_frames,
                     video.decoder.submit_full,
                     video.stream.malformed_rtp_packets,
                     video.stream.malformed_payloads,
                     video.stream.rtp_sequence_gaps,
                     video.stream.dropped_fragments,
                     video.stream.unsupported_payloads,
                     video.stream.access_units_dropped_before_config,
                     video.stream.access_units_dropped_pool_exhausted,
                     video.stream.access_units_dropped_overflow,
                     video.decoder.decode_failures,
                     video.decoder.frame_overwrites);

  auto const& latency = snapshot.frame_latency;
  if (latency.samples > 0 && latency.latest_stage_durations.has_value()) {
    auto const& d = *latency.latest_stage_durations;
    SPDLOG_LOGGER_INFO(video_log,
                       "latency_current: frame={} rtp={} "
                       "packet_receive={:.3f}ms depayload={:.3f}ms "
                       "decoder_submit={:.3f}ms decoder_queue={:.3f}ms "
                       "decoder_start={:.3f}ms decode={:.3f}ms "
                       "decoder_output={:.3f}ms render_queue={:.3f}ms "
                       "blt={:.3f}ms compose={:.3f}ms "
                       "render={:.3f}ms present={:.3f}ms pipeline={:.3f}ms "
                       "gpu_d3d_copy={:.3f}ms gpu_d3d_blt={:.3f}ms gpu_gl_draw={:.3f}ms",
                       latency.latest_frame_id.value_or(0),
                       latency.latest_rtp_timestamp.value_or(0),
                       d.packet_receive_ms,
                       d.depayload_ms,
                       d.decoder_submit_ms,
                       d.decoder_queue_ms,
                       d.decoder_start_ms,
                       d.decode_ms,
                       d.decoder_output_ms,
                       d.render_queue_ms,
                       d.blt_ms,
                       d.compose_ms,
                       d.render_ms,
                       d.present_ms,
                       d.pipeline_ms,
                       d.d3d_copy_gpu_ms,
                       d.d3d_blt_gpu_ms,
                       d.gl_draw_gpu_ms);
  }

  if (latency.samples > 0 || latency.latest_trace_age_ms.has_value()) {
    SPDLOG_LOGGER_INFO(metrics_log,
                       "latency_window: samples={} packet_receive_mean={:.3f}ms "
                       "depayload_mean={:.3f}ms decoder_submit_mean={:.3f}ms "
                       "decoder_queue_mean={:.3f}ms decoder_start_mean={:.3f}ms "
                       "decode_mean={:.3f}ms decoder_output_mean={:.3f}ms "
                       "render_queue_mean={:.3f}ms blt_mean={:.3f}ms "
                       "compose_mean={:.3f}ms render_mean={:.3f}ms "
                       "present_mean={:.3f}ms pipeline_mean={:.3f}ms "
                       "gpu_d3d_copy_mean={:.3f}ms gpu_d3d_blt_mean={:.3f}ms gpu_gl_draw_mean={:.3f}ms "
                       "p50={:.3f}ms p95={:.3f}ms p99={:.3f}ms "
                       "trace_age_ms={:.3f} stale={} trace_drops={}",
                       latency.samples,
                       latency.packet_receive.mean_ms,
                       latency.depayload.mean_ms,
                       latency.decoder_submit.mean_ms,
                       latency.decoder_queue.mean_ms,
                       latency.decoder_start.mean_ms,
                       latency.decode.mean_ms,
                       latency.decoder_output.mean_ms,
                       latency.render_queue.mean_ms,
                       latency.blt.mean_ms,
                       latency.compose.mean_ms,
                       latency.render.mean_ms,
                       latency.present.mean_ms,
                       latency.pipeline.mean_ms,
                       latency.d3d_copy_gpu.mean_ms,
                       latency.d3d_blt_gpu.mean_ms,
                       latency.gl_draw_gpu.mean_ms,
                       latency.pipeline.p50_ms,
                       latency.pipeline.p95_ms,
                       latency.pipeline.p99_ms,
                       latency.latest_trace_age_ms.value_or(0.0),
                       latency.stale,
                       latency.dropped_traces);
  }
}

}  // namespace gargoyle::metrics
