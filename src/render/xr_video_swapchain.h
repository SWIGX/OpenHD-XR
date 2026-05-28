#pragma once

#include <array>
#include <vector>

#include "base/clock.h"
#include "render/gl_gpu_timer.h"
#include "render/interop/selected_video_texture.h"
#include "render/video_quad.h"
#include "render/xr_context.h"
#include "video/video_types.h"

namespace gargoyle::render {

struct XrVideoSwapchainLayout {
  int source_width = 0;
  int source_height = 0;
  int output_width = 0;
  int output_height = 0;
  int source_rect_x = 0;
  int source_rect_y = 0;
  int source_rect_width = 0;
  int source_rect_height = 0;
  float source_horizontal_fov = 0.0f;
  float source_vertical_fov = 0.0f;
};

class XrVideoSwapchain {
 public:
  bool create(XrInstance instance, XrSession session, int64_t color_format, int width, int height);
  bool create(XrInstance instance, XrSession session, int64_t color_format, XrVideoSwapchainLayout layout);
  bool update(video::DecodedFrame& frame, std::array<float, 4> const& clear_color = {0.0f, 0.0f, 0.0f, 0.0f});

  [[nodiscard]] bool matches(int width, int height) const noexcept {
    return swapchain_ != XR_NULL_HANDLE && source_width_ == width && source_height_ == height && width_ == width &&
           height_ == height;
  }

  [[nodiscard]] bool matches(XrVideoSwapchainLayout const& layout) const noexcept {
    return swapchain_ != XR_NULL_HANDLE && source_width_ == layout.source_width &&
           source_height_ == layout.source_height && width_ == layout.output_width && height_ == layout.output_height &&
           source_rect_x_ == layout.source_rect_x && source_rect_y_ == layout.source_rect_y &&
           source_rect_width_ == layout.source_rect_width && source_rect_height_ == layout.source_rect_height &&
           source_horizontal_fov_ == layout.source_horizontal_fov &&
           source_vertical_fov_ == layout.source_vertical_fov;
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

  [[nodiscard]] int source_width() const noexcept {
    return source_width_;
  }

  [[nodiscard]] int source_height() const noexcept {
    return source_height_;
  }

  [[nodiscard]] base::TimePoint last_blt_queued() const noexcept {
    return texture_.last_blt_queued();
  }

  [[nodiscard]] double last_copy_gpu_ms() const noexcept {
    return texture_.last_copy_gpu_ms();
  }

  [[nodiscard]] double last_blt_gpu_ms() const noexcept {
    return texture_.last_blt_gpu_ms();
  }

  [[nodiscard]] double last_gl_draw_gpu_ms() const noexcept {
    return gl_timer_.last_ms();
  }

  void destroy();

 private:
  XrInstance instance_ = XR_NULL_HANDLE;
  XrSwapchain swapchain_ = XR_NULL_HANDLE;
  std::vector<XrSwapchainImageOpenGLKHR> images_;
  std::vector<std::uint32_t> fbos_;
  SelectedVideoTexture texture_;
  VideoQuad quad_;
  GlGpuTimerRing gl_timer_;
  int width_ = 0;
  int height_ = 0;
  int source_width_ = 0;
  int source_height_ = 0;
  int source_rect_x_ = 0;
  int source_rect_y_ = 0;
  int source_rect_width_ = 0;
  int source_rect_height_ = 0;
  float source_horizontal_fov_ = 0.0f;
  float source_vertical_fov_ = 0.0f;
};

}  // namespace gargoyle::render
