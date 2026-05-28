#pragma once

#include "base/sink_concept.h"
#include "hud/canvas.h"
#include "hud/hud_state.h"

namespace gargoyle::hud {

// Layout slot a panel is asked to draw into. The HudRenderer assigns each
// enabled panel a rectangular region inside the canvas (top-left origin)
// and the panel is responsible for clipping/wrapping its content to fit.
struct PanelRegion {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

// A HudPanel knows how to draw itself into a region of a Canvas given the
// current HudState. The contract is noexcept + void; panels are value
// types held by HudRenderer.
template <class P>
concept HudPanel = requires(P p, Canvas& canvas, PanelRegion const& region, HudState const& state) {
  { p.render(canvas, region, state) } noexcept -> std::same_as<void>;
};

}  // namespace gargoyle::hud
