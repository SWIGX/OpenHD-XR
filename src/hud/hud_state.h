#pragma once

// Application-built per-frame state that the HUD subsystem reads.
// Constructed once per frame in the application loop from HUD models
// prepared by background subsystems. HUD never owns or mutates these models.

namespace gargoyle::hud {

class MetricsPanelModel;

struct HudState {
  MetricsPanelModel const* metrics_panel = nullptr;
  // future: mavlink::Telemetry const* mavlink = nullptr;
};

}  // namespace gargoyle::hud
