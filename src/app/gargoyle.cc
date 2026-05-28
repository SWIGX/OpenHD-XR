#define GG_LOG_CONTEXT "app"
#include "app/gargoyle.h"

#include <chrono>

#include "app/render_loop.h"
#include "base/log.h"
#include "hud/metrics_panel_model.h"
#include "metrics/constants.h"
#include "metrics/sample_channel.h"
#include "metrics/scheduler.h"
#include "render/flat_renderer.h"
#include "render/xr_renderer.h"
#include "video/frame_trace.h"

namespace gargoyle::app {

Gargoyle::Gargoyle(AppConfig const& config)
    : config_{config},
      video_pipeline_{config.video_codec},
      mavlink_rx_{net::NoopPacketHandler{}} {}

int Gargoyle::run() {
  if (config_.video_codec == video::Codec::H265) {
    GG_ERROR("H.265 RTP depayload is not yet implemented");
    return 1;
  }

  if (!start_subsystems()) {
    return 1;
  }

  int const rc = config_.flatmode ? run_with_renderer<render::FlatRenderer>() : run_with_renderer<render::XrRenderer>();
  stop_subsystems();
  return rc;
}

bool Gargoyle::start_subsystems() {
  if (!video_pipeline_.start(config_.video_port)) {
    return false;
  }
  if (!mavlink_rx_.start(config_.mavlink_port)) {
    video_pipeline_.stop();
    return false;
  }
  return true;
}

void Gargoyle::stop_subsystems() noexcept {
  mavlink_rx_.stop();
  video_pipeline_.stop();
}

template <class R>
int Gargoyle::run_with_renderer() {
  metrics::SampleChannel<video::FrameTrace, metrics::kFrameTraceSampleCapacity> frame_traces;
  hud::MetricsPanelModel metrics_panel;

  hud::HudConfig const initial_hud{
      .metrics = config_.metrics_layout,
      .video = config_.video_layout,
      .mavlink_visible = config_.mavlink_visible,
  };

  R renderer{frame_traces.publisher(), initial_hud};
  if (!renderer.initialize()) {
    return 1;
  }

  metrics::ScheduleConfig metrics_schedule{};
  metrics_schedule.log_enabled = config_.metrics_log_enabled;
  metrics_schedule.metrics_panel_enabled = config_.metrics_panel_enabled;
  metrics_schedule.drain_interval = config_.metrics_drain_interval;
  metrics_schedule.log_interval = config_.metrics_log_interval;
  metrics_schedule.metrics_panel_interval = config_.metrics_panel_interval;
  metrics_schedule.metrics_panel_rate_interval = config_.metrics_panel_rate_interval;
  metrics_schedule.log_latency_window = config_.metrics_log_latency_window;
  metrics_schedule.metrics_panel_latency_window = config_.metrics_panel_latency_window;

  metrics::Scheduler<net::UdpReceiver<net::NoopPacketHandler>, video::VideoPipeline<>, R> metrics{
      mavlink_rx_, video_pipeline_, renderer, frame_traces, metrics_panel, metrics_schedule};

  metrics.start();
  run_render_loop(renderer, video_pipeline_, metrics_panel, std::chrono::seconds{config_.quit_after_sec});

  metrics.stop();
  renderer.shutdown();
  return 0;
}

template int Gargoyle::run_with_renderer<render::FlatRenderer>();
template int Gargoyle::run_with_renderer<render::XrRenderer>();

}  // namespace gargoyle::app
