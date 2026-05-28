#pragma once

#include <chrono>
#include <cstdint>

#include "base/cache_isolated_atomic.h"
#include "base/clock.h"
#include "hud/hud_config.h"
#include "hud/hud_renderer.h"
#include "hud/hud_state.h"
#include "metrics/constants.h"
#include "render/gl_gpu_timer.h"
#include "render/interop/selected_video_texture.h"
#include "render/snapshot.h"
#include "render/video_quad.h"
#include "video/frame_trace.h"
#include "video/video_types.h"

// Forward-declare SDL types to keep <SDL3/SDL.h> out of this header.
struct SDL_Window;
struct SDL_GLContextState;
using SDL_GLContext = SDL_GLContextState*;

namespace gargoyle::render {

class FlatRenderer {
 public:
  FlatRenderer(metrics::FrameTracePublisher frame_traces, hud::HudConfig initial_hud) noexcept;
  ~FlatRenderer();
  FlatRenderer(FlatRenderer const&) = delete;
  FlatRenderer& operator=(FlatRenderer const&) = delete;

  // Creates the SDL window, opens a GL 4.6 core context, loads glad.
  bool initialize();

  bool wait_frame();

  void submit_video_frame(video::DecodedFrame& frame);

  void update_hud(hud::HudState const& state) noexcept;

  void present_frame();

  [[nodiscard]] bool wants_to_quit() const noexcept {
    return quit_requested_;
  }

  [[nodiscard]] MetricsSnapshot snapshot() const noexcept;

  void shutdown() noexcept;

 private:
  metrics::FrameTracePublisher frame_traces_;
  SDL_Window* window_ = nullptr;
  SDL_GLContext gl_ = nullptr;
  SelectedVideoTexture video_texture_;
  VideoQuad video_quad_;
  GlGpuTimerRing gl_timer_;
  hud::HudConfig hud_config_;
  hud::HudRenderer hud_;
  video::FrameTrace latest_presented_{};
  // Frame-pacing fallback for when the GL swap does not block on vsync.
  // 0 interval disables the cap. See present_frame() / initialize().
  std::chrono::nanoseconds frame_interval_{0};
  base::TimePoint last_present_{};
  std::uint64_t update_count_ = 0;
  std::uint64_t render_count_ = 0;

  struct Counters {
    base::CacheIsolatedAtomicU64 frames_submitted;
    base::CacheIsolatedAtomicU64 frames_presented;
    base::CacheIsolatedAtomicU64 texture_update_failures;
    base::CacheIsolatedAtomicU64 present_calls;
  };

  Counters counters_;
  bool has_video_ = false;
  bool sample_pending_ = false;
  bool quit_requested_ = false;
};

}  // namespace gargoyle::render
