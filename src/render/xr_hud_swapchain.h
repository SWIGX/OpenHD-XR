#pragma once

// XR swapchain for the HUD layer. Owns one XrSwapchain of size matching
// the HUD canvas, plus the GL framebuffers and shader used to blit the
// canvas pixels into each acquired image. The renderer submits the
// resulting swapchain as a composition-layer quad (see xr_layers.h).
//
// Modeled on the acquire/wait/release pattern in xr_video_swapchain.{h,cc}.
// Kept as a separate copy rather than a shared template until a third
// swapchain exists.

#include <cstdint>
#include <span>
#include <vector>

#include "render/xr_context.h"

namespace gargoyle::hud {
class HudRenderer;
}  // namespace gargoyle::hud

namespace gargoyle::render {

class XrHudSwapchain {
 public:
  bool create(XrInstance instance, XrSession session, int64_t color_format, int width, int height);

  // Acquires an image, uploads `pixels` (RGBA8, width x height matching
  // the swapchain), blits them into the image's FBO, and releases it.
  bool update(std::span<std::uint8_t const> pixels, int pixels_width, int pixels_height);

  [[nodiscard]] bool matches(int width, int height) const noexcept {
    return swapchain_ != XR_NULL_HANDLE && width_ == width && height_ == height;
  }

  [[nodiscard]] XrSwapchain handle() const noexcept {
    return swapchain_;
  }

  [[nodiscard]] int width() const noexcept {
    return width_;
  }

  [[nodiscard]] int height() const noexcept {
    return height_;
  }

  void destroy();

 private:
  bool ensure_blit_pipeline();
  void destroy_blit_pipeline();

  XrInstance instance_ = XR_NULL_HANDLE;
  XrSwapchain swapchain_ = XR_NULL_HANDLE;
  std::vector<XrSwapchainImageOpenGLKHR> images_;
  std::vector<std::uint32_t> fbos_;
  int width_ = 0;
  int height_ = 0;

  // Source texture we upload HUD pixels into before blitting into the
  // acquired swapchain image. One texture, reused across frames.
  std::uint32_t source_texture_ = 0;

  // Fullscreen quad blit pipeline.
  std::uint32_t blit_program_ = 0;
  std::uint32_t blit_vao_ = 0;
  std::uint32_t blit_vbo_ = 0;
};

}  // namespace gargoyle::render
