#pragma once

// HUD rasterizer + GL upload. Holds a pixel Canvas plus all the OpenGL
// resources needed to render the canvas as a textured fullscreen quad on
// top of whatever the renderer just drew.
//
// update() asks each enabled panel to draw into its assigned region of
// the canvas, then re-uploads the pixel buffer to the GL texture if
// anything changed. draw() blits the textured quad over the current
// viewport.

#include <cstdint>
#include <span>

#include "hud/canvas.h"
#include "hud/hud_config.h"
#include "hud/hud_state.h"
#include "hud/metrics_panel.h"

namespace gargoyle::hud {

class HudRenderer {
 public:
  bool initialize(int width = 1024, int height = 512);

  void update(HudState const& state, HudConfig const& config);
  void draw(int viewport_w, int viewport_h);

  // Exposes the most-recently-rendered RGBA buffer for renderers that
  // need to upload it elsewhere (e.g. XrHudSwapchain blitting it into an
  // XR swapchain image).
  [[nodiscard]] std::span<std::uint8_t const> last_pixels() const noexcept {
    return canvas_.pixels();
  }

  [[nodiscard]] int canvas_width() const noexcept {
    return canvas_.width();
  }

  [[nodiscard]] int canvas_height() const noexcept {
    return canvas_.height();
  }

  [[nodiscard]] bool visible() const noexcept {
    return visible_;
  }

  void shutdown() noexcept;

 private:
  void run_panels(HudState const& state, HudConfig const& config);
  void upload_to_gl();

  Canvas canvas_;
  MetricsPanel metrics_panel_;

  std::uint32_t program_ = 0;
  std::uint32_t vao_ = 0;
  std::uint32_t vbo_ = 0;
  std::uint32_t texture_ = 0;
  bool visible_ = false;
  // Tracks whether the canvas pixels changed since the last upload to
  // avoid re-uploading an identical frame.
  std::uint64_t canvas_revision_ = 0;
  std::uint64_t uploaded_revision_ = 0;
};

}  // namespace gargoyle::hud
