#pragma once

// OpenXR stereo renderer.
//
// pImpl'd: <openxr/openxr.h> and <windows.h> never appear in this header,
// so callers and downstream code stay free of the OpenXR/Win32 macro
// pollution. All OpenXR state lives inside Impl.
//
// Presented frame traces are published into the metrics-owned channel
// via the publisher handed in at construction.

#include <memory>

#include "hud/hud_config.h"
#include "hud/hud_state.h"
#include "metrics/constants.h"
#include "render/snapshot.h"
#include "video/video_types.h"

namespace gargoyle::render {

class XrRenderer {
 public:
  XrRenderer(metrics::FrameTracePublisher frame_traces, hud::HudConfig initial_hud);
  ~XrRenderer();
  XrRenderer(XrRenderer const&) = delete;
  XrRenderer& operator=(XrRenderer const&) = delete;
  XrRenderer(XrRenderer&&) = delete;
  XrRenderer& operator=(XrRenderer&&) = delete;

  bool initialize();
  bool wait_frame();
  void submit_video_frame(video::DecodedFrame& frame);
  void update_hud(hud::HudState const& state) noexcept;
  void present_frame();
  [[nodiscard]] MetricsSnapshot snapshot() const noexcept;
  [[nodiscard]] bool wants_to_quit() const noexcept;
  void shutdown() noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace gargoyle::render
