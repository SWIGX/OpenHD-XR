#pragma once

// VA-API -> EGL DMA-BUF interop for Linux. Receives a VaapiFrameHandle
// from the FFmpeg vaapi decoder, exports the surface as DRM-PRIME, and
// imports the result as an EGLImage bound to a GL_TEXTURE_2D.
//
// Linux-only target; the file is added to gargoyle_render's source list
// under the `elseif (UNIX AND NOT APPLE)` branch in src/CMakeLists.txt.

#include "render/interop/video_texture.h"
#include "base/clock.h"
#include "video/video_types.h"

#include <cstdint>

namespace gargoyle::render {

class DmaBufEglTexture {
 public:
  bool initialize();
  bool update(video::DecodedFrame& frame);
  bool lock() { return true; }
  void unlock() {}
  [[nodiscard]] std::uint32_t texture_id() const noexcept { return gl_texture_; }
  [[nodiscard]] std::uint32_t texture_target() const noexcept;
  [[nodiscard]] bool flip_y() const noexcept { return false; }
  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }
  [[nodiscard]] base::TimePoint last_blt_queued() const noexcept { return last_update_; }
  [[nodiscard]] double last_copy_gpu_ms() const noexcept { return 0.0; }
  [[nodiscard]] double last_blt_gpu_ms() const noexcept { return 0.0; }
  void shutdown();

 private:
  video::FrameLease owner_;
  void* egl_image_ = nullptr;
  std::uint32_t gl_texture_ = 0;
  int width_ = 0;
  int height_ = 0;
  base::TimePoint last_update_{};
};

static_assert(VideoTexture<DmaBufEglTexture>);

}  // namespace gargoyle::render
