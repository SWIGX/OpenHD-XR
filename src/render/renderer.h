#pragma once

#include <concepts>

#include "hud/hud_state.h"
#include "render/snapshot.h"
#include "video/video_types.h"

namespace gargoyle::render {

template <typename R>
concept Renderer = requires(R r, R const cr, video::DecodedFrame& frame, hud::HudState const& hs) {
  { r.initialize() } -> std::convertible_to<bool>;
  { r.wait_frame() } -> std::same_as<bool>;
  { r.submit_video_frame(frame) } -> std::same_as<void>;
  { r.update_hud(hs) } -> std::same_as<void>;
  { r.present_frame() } -> std::same_as<void>;
  { cr.snapshot() } -> std::same_as<MetricsSnapshot>;
  { cr.wants_to_quit() } -> std::convertible_to<bool>;
  r.shutdown();
};

}  // namespace gargoyle::render
