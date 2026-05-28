#pragma once

#include <chrono>

#include "base/clock.h"
#include "base/log.h"
#include "hud/hud_state.h"
#include "hud/metrics_panel_model.h"
#include "render/renderer.h"

namespace gargoyle::app {

// Application render loop glue. Renderers own graphics/event constraints;
// this loop only moves latest decoded frames into the renderer and hands the
// HUD a frame-scoped view of the already-prepared metrics panel model.
template <render::Renderer R, class FrameSource>
void run_render_loop(R& renderer,
                     FrameSource& frames,
                     hud::MetricsPanelModel& metrics_panel,
                     std::chrono::seconds quit_after) {
  auto const start = base::now();
  while (!renderer.wants_to_quit()) {
    if (!renderer.wait_frame()) {
      if (quit_after.count() > 0 && base::now() - start >= quit_after) {
        GG_INFO("--quit-after elapsed; exiting");
        break;
      }
      continue;
    }

    if (auto frame = frames.take_latest_frame()) {
      renderer.submit_video_frame(*frame);
    }

    metrics_panel.drain();
    hud::HudState hud_state{
        .metrics_panel = &metrics_panel,
    };
    renderer.update_hud(hud_state);
    renderer.present_frame();

    if (quit_after.count() > 0 && base::now() - start >= quit_after) {
      GG_INFO("--quit-after elapsed; exiting");
      break;
    }
  }
}

}  // namespace gargoyle::app
