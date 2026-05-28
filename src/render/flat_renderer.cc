#include "render/flat_renderer.h"

#include <SDL3/SDL.h>
#include <glad/gl.h>

#include <chrono>
#include <thread>

#include "base/clock.h"
#include "base/diag.h"
#include "base/log.h"

namespace gargoyle::render {

namespace {

base::DiagGate const& flat_diag_gate() noexcept {
  static base::DiagGate const gate{"GARGOYLE_FLAT_RENDER_DIAG"};
  return gate;
}

}  // namespace

FlatRenderer::FlatRenderer(metrics::FrameTracePublisher frame_traces, hud::HudConfig initial_hud) noexcept
    : frame_traces_{frame_traces},
      hud_config_{initial_hud} {}

FlatRenderer::~FlatRenderer() {
  shutdown();
}

bool FlatRenderer::initialize() {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    GG_ERROR("SDL_Init: {}", SDL_GetError());
    return false;
  }

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

  // Pass SDL_WINDOW_RESIZABLE so we can verify viewport handling by dragging
  // the window edges.
  window_ = SDL_CreateWindow("gargoyle (flat)", 1280, 720, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
  if (!window_) {
    GG_ERROR("SDL_CreateWindow: {}", SDL_GetError());
    return false;
  }

  gl_ = SDL_GL_CreateContext(window_);
  if (!gl_) {
    GG_ERROR("SDL_GL_CreateContext: {}", SDL_GetError());
    return false;
  }

  if (!gladLoadGL(SDL_GL_GetProcAddress)) {
    GG_ERROR("gladLoadGL failed");
    return false;
  }

  if (!video_texture_.initialize()) {
    return false;
  }
  if (!video_quad_.initialize()) {
    return false;
  }
  if (!hud_.initialize()) {
    return false;
  }

  // Pacing: prefer real vsync. Try adaptive (-1), then hard vsync (1).
  // Crucially, some drivers/compositors silently ignore the swap interval
  // in flat mode (SwapWindow returns immediately), so we ALSO compute
  // a frame-interval cap below as a fallback. Without it, a non-blocking
  // swap lets this loop spin at thousands of fps, burning CPU/GPU and
  // needlessly contending with the decode thread on the shared D3D11 device.
  if (!SDL_GL_SetSwapInterval(-1) && !SDL_GL_SetSwapInterval(1)) {
    GG_WARN("SDL_GL_SetSwapInterval failed: {}", SDL_GetError());
  }
  int swap_interval = 0;
  SDL_GL_GetSwapInterval(&swap_interval);

  // Frame-cap target = display refresh (fall back to 60 Hz if unknown).
  SDL_DisplayID const display = SDL_GetDisplayForWindow(window_);
  if (SDL_DisplayMode const* mode = SDL_GetCurrentDisplayMode(display); mode != nullptr && mode->refresh_rate > 0.0f) {
    frame_interval_ = std::chrono::nanoseconds{static_cast<std::int64_t>(1'000'000'000.0 / mode->refresh_rate)};
  } else {
    frame_interval_ = std::chrono::nanoseconds{1'000'000'000 / 60};
  }
  last_present_ = base::now();

  GG_INFO("FlatRenderer initialized: GL {} (swap_interval={}, frame_cap={}us)",
          reinterpret_cast<char const*>(glGetString(GL_VERSION)),
          swap_interval,
          std::chrono::duration_cast<std::chrono::microseconds>(frame_interval_).count());
  return true;
}

void FlatRenderer::submit_video_frame(video::DecodedFrame& frame) {
  ++update_count_;
  latest_presented_.stamps = frame.stamps;
  latest_presented_.stamps.render_begin = base::now();
  auto const& gate = flat_diag_gate();
  if (!video_texture_.update(frame)) {
    counters_.texture_update_failures.increment();
    sample_pending_ = false;
    if (gate.should_log(update_count_)) {
      GG_DEBUG("flat_renderer: update={} failed frame={} rtp={} size={}x{}",
               update_count_,
               frame.frame_id,
               frame.rtp_timestamp,
               frame.width,
               frame.height);
    }
    return;
  }
  counters_.frames_submitted.increment();
  latest_presented_.frame_id = frame.frame_id;
  latest_presented_.rtp_timestamp = frame.rtp_timestamp;
  latest_presented_.stamps.blt_queued = video_texture_.last_blt_queued();
  latest_presented_.stamps.d3d_copy_gpu_ms = video_texture_.last_copy_gpu_ms();
  latest_presented_.stamps.d3d_blt_gpu_ms = video_texture_.last_blt_gpu_ms();
  has_video_ = true;
  sample_pending_ = true;
  if (gate.should_log(update_count_)) {
    GG_DEBUG("flat_renderer: update={} ok frame={} rtp={} size={}x{}",
             update_count_,
             frame.frame_id,
             frame.rtp_timestamp,
             frame.width,
             frame.height);
  }
}

bool FlatRenderer::wait_frame() {
  SDL_Event ev;
  while (SDL_PollEvent(&ev)) {
    if (ev.type == SDL_EVENT_QUIT) {
      quit_requested_ = true;
    } else if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.key == SDLK_ESCAPE) {
      quit_requested_ = true;
    } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && ev.key.key == SDLK_M) {
      hud_config_.metrics.visible = !hud_config_.metrics.visible;
      GG_INFO("metrics overlay {}", hud_config_.metrics.visible ? "enabled" : "disabled");
    } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && ev.key.key == SDLK_T) {
      hud_config_.mavlink_visible = !hud_config_.mavlink_visible;
      GG_INFO("MAVLink overlay {}", hud_config_.mavlink_visible ? "enabled" : "disabled");
    }
  }

  if (frame_interval_.count() > 0) {
    auto const target = last_present_ + frame_interval_;
    auto const now = base::now();
    if (now < target) {
      std::this_thread::sleep_for(target - now);
      last_present_ = target;
    } else {
      last_present_ = now;
    }
  }
  return !quit_requested_;
}

void FlatRenderer::update_hud(hud::HudState const& state) noexcept {
  hud_.update(state, hud_config_);
}

void FlatRenderer::present_frame() {
  counters_.present_calls.increment();
  ++render_count_;
  auto const& gate = flat_diag_gate();
  bool const detail = gate.should_log(render_count_, 150, 300);

  int w = 0;
  int h = 0;
  SDL_GetWindowSize(window_, &w, &h);
  glViewport(0, 0, w, h);
  glClearColor(0.05f, 0.10f, 0.20f, 1.0f);  // dark blue
  glClear(GL_COLOR_BUFFER_BIT);

  bool presented = false;
  video::FrameTrace sample{};
  if (has_video_) {
    if (video_texture_.lock()) {
      bool const gl_timer_active = gl_timer_.begin();
      video_quad_.draw(video_texture_.texture_target(),
                       video_texture_.texture_id(),
                       w,
                       h,
                       video_texture_.width(),
                       video_texture_.height(),
                       video_texture_.flip_y());
      gl_timer_.end(gl_timer_active);
      video_texture_.unlock();
      latest_presented_.stamps.gl_draw_gpu_ms = gl_timer_.last_ms();
    } else {
      // Lock failed; draw waiting surface so it is not just black.
      sample_pending_ = false;
      video_quad_.draw_waiting(w, h);
    }
  } else {
    video_quad_.draw_waiting(w, h);
  }

  hud_.draw(w, h);
  if (has_video_ && sample_pending_) {
    latest_presented_.stamps.render_submit = base::now();
    sample = latest_presented_;
    presented = true;
    sample_pending_ = false;
  }

  if (detail) {
    GG_DEBUG("flat_renderer: render={} before_swap", render_count_);
  }
  SDL_GL_SwapWindow(window_);  // blocks on vsync
  if (detail) {
    GG_DEBUG("flat_renderer: render={} after_swap", render_count_);
  }
  if (presented) {
    sample.stamps.present_returned = base::now();
    counters_.frames_presented.increment();
  }
  if (gate.should_log(render_count_)) {
    GG_DEBUG("flat_renderer: render={} has_video={} presented={} frame={}",
             render_count_,
             has_video_,
             presented,
             presented ? sample.frame_id : latest_presented_.frame_id);
  }

  if (presented) {
    (void)frame_traces_.publish(sample);
  }
}

MetricsSnapshot FlatRenderer::snapshot() const noexcept {
  return MetricsSnapshot{
      .frames_submitted = counters_.frames_submitted.load(),
      .frames_presented = counters_.frames_presented.load(),
      .texture_update_failures = counters_.texture_update_failures.load(),
      .present_calls = counters_.present_calls.load(),
  };
}

void FlatRenderer::shutdown() noexcept {
  if (gl_) {
    hud_.shutdown();
    video_quad_.shutdown();
    gl_timer_.shutdown();
    video_texture_.shutdown();
  }
  if (gl_) {
    SDL_GL_DestroyContext(gl_);
    gl_ = nullptr;
  }
  if (window_) {
    SDL_DestroyWindow(window_);
    window_ = nullptr;
  }
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

}  // namespace gargoyle::render
