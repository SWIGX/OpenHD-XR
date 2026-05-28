#pragma once

// Renderer-side concept for binding a decoded frame's hardware
// handle to a GL texture. Lives under render/ because the implementations
// pull GL/WGL/EGL extensions; the video pipeline never sees these.
//
// flip_y() reports the texture's native vertical orientation:
//   true  - texture rows go top-to-bottom (D3D11 convention).
//           VideoQuad samples it with a V-flip uniform set.
//   false - texture rows go bottom-to-top (GL/EGL convention).
//
// lock()/unlock() bracket the GL draw that samples the texture; on
// platforms where the underlying API requires explicit synchronization
// (e.g. WGL_NV_DX_interop2) this is the place it happens.

#include "video/video_types.h"

#include <concepts>
#include <cstdint>

namespace gargoyle::render {

template <typename T>
concept VideoTexture = requires(T t, video::DecodedFrame& frame) {
  { t.initialize() } -> std::same_as<bool>;
  { t.update(frame) } -> std::same_as<bool>;
  { t.lock() } -> std::same_as<bool>;
  { t.unlock() } -> std::same_as<void>;
  { t.texture_id() } -> std::same_as<std::uint32_t>;
  { t.texture_target() } -> std::same_as<std::uint32_t>;
  { t.flip_y() } -> std::same_as<bool>;
  { t.width() } -> std::same_as<int>;
  { t.height() } -> std::same_as<int>;
  t.shutdown();
};

}  // namespace gargoyle::render
