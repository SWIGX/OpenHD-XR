#pragma once

#include <array>

namespace gargoyle::hud {

enum class PanelLayerType {
  Auto,
  Flat,
  Cylinder,
  Equirect,
  Equirect2,
};

// HUD placement in XR: head-locked (always in front of the user, following
// gaze) vs world-locked (fixed in the scene). Both Flat renderings ignore
// this field.
enum class HudPlacement {
  HeadLocked,
  WorldLocked,
};

struct PanelConfig {
  bool visible = false;
  HudPlacement placement = HudPlacement::HeadLocked;
  float scale = 1.0f;
  float depth = 1.0f;
  float x_offset = 0.0f;
  float y_offset = 0.0f;
  float pitch = 0.0f;
  float yaw = 0.0f;
  float roll = 0.0f;
  float radius = 0.0f;
  float source_horizontal_fov_deg = 0.0f;
  float source_vertical_fov_deg = 0.0f;
  PanelLayerType layer_type = PanelLayerType::Auto;
  std::array<float, 4> padded_sphere_color{0.0f, 0.0f, 0.0f, 0.0f};

  friend bool operator==(PanelConfig const&, PanelConfig const&) = default;
};

// Visibility + layout knobs. Per-MAVLink-field toggles will land here
// alongside MavlinkPanel as that panel grows; for now the panel is a stub
// and a single visibility bool is enough.
struct HudConfig {
  PanelConfig metrics;
  PanelConfig video;
  bool mavlink_visible = false;
};

}  // namespace gargoyle::hud
