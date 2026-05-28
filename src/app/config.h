#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

#include "app/cli.h"
#include "hud/hud_config.h"
#include "video/codec.h"

namespace gargoyle::app {

// Unified layout and geometry defaults for OpenXR composition layers.
// Field semantics (see hud::PanelConfig):
//   placement: HeadLocked (attached to headset gaze) or WorldLocked (fixed in world tracking space).
//   scale    : Positive multiplier (~0.5..3.0). Stretches width and height proportionally.
//   depth    : Quad/cylinder fallback distance from the viewer's eyes in meters (typically 0.5..5.0).
//   x_offset : Horizontal translation in meters (+X right).
//   y_offset : Vertical translation in meters (+Y up).
//   pitch    : Tilt around local X-axis in degrees (-90..90). Negative tilts towards the eyes.
//   yaw      : Rotation around local Y-axis in degrees (-180..180). Negative turns left.
//   roll     : Clockwise rotation around local Z-axis in degrees (-180..180).
//   radius   : Curvature radius in meters. Values above 0.1 prefer an equirectangular sphere segment,
//              then fall back to a cylinder if equirectangular layers are unavailable.
//   source_horizontal_fov_deg: Horizontal field of view represented by the video source.
//   source_vertical_fov_deg  : Optional vertical FOV; 0 derives it from horizontal FOV and source aspect.

namespace defaults {

inline constexpr hud::PanelConfig kVideoLayout{
    .visible = true,
    .placement = hud::HudPlacement::WorldLocked,
    .scale = 1.0f,
    .depth = 8.0f,
    .x_offset = 0.0f,
    .y_offset = 0.0f,
    .pitch = 0.0f,
    .yaw = 0.0f,
    .roll = 0.0f,
    .radius = 10.0f,
    .source_horizontal_fov_deg = 90.0f,
    .source_vertical_fov_deg = 0.0f,
    .layer_type = hud::PanelLayerType::Equirect,
    .padded_sphere_color = {200.0f, 100.0f, 0.0f, 0.0f},
};

inline constexpr hud::PanelConfig kMetricsLayout{
    .visible = true,
    .placement = hud::HudPlacement::HeadLocked,
    .scale = 0.8f,
    .depth = 0.8f,
    .x_offset = 0.0f,
    .y_offset = -0.35f,
    .pitch = -15.0f,
    .yaw = 0.0f,
    .roll = 0.0f,
    .radius = 0.0f,
    .layer_type = hud::PanelLayerType::Cylinder,
};

}  // namespace defaults

struct AppConfig {
  bool flatmode = false;
  int quit_after_sec = 0;
  video::Codec video_codec = video::Codec::H264;

  std::uint16_t video_port = 5600;
  std::uint16_t mavlink_port = 14550;

  // Metrics scheduler settings (mapped onto metrics::ScheduleConfig in
  // Gargoyle::run_with_renderer). Defaults mirror ScheduleConfig's own
  // defaults so an absent [metrics] section behaves identically.
  bool metrics_log_enabled = true;
  bool metrics_panel_enabled = true;
  std::chrono::milliseconds metrics_log_latency_window{std::chrono::seconds{5}};
  std::chrono::milliseconds metrics_panel_latency_window{250};
  std::chrono::milliseconds metrics_drain_interval{8};
  std::chrono::milliseconds metrics_log_interval{std::chrono::seconds{1}};
  std::chrono::milliseconds metrics_panel_interval{8};
  std::chrono::milliseconds metrics_panel_rate_interval{500};

  // Visibility of the (not yet implemented) MAVLink HUD overlay.
  bool mavlink_visible = false;

  hud::PanelConfig metrics_layout = defaults::kMetricsLayout;
  hud::PanelConfig video_layout = defaults::kVideoLayout;
};

// Loads TOML configuration from the default path,
// applies the settings, then overrides them with any flags present in the parsed CLI.
std::expected<AppConfig, std::string> load_config(ParsedCli const& cli,
                                                  std::string_view fallback_path = "gargoyle.toml");

}  // namespace gargoyle::app
