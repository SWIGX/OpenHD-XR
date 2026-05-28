#pragma once

#include <string>
#include <vector>

#include "hud/canvas.h"
#include "hud/hud_panel.h"
#include "hud/hud_state.h"

namespace gargoyle::hud {

class MetricsPanel {
 public:
  // Pixel height of the rendered metrics panel. Callers use this when allocating
  // a region on the HUD canvas so the panel does not get clipped or letterboxed.
  static constexpr int kPanelHeight = 145;

  static void render(Canvas& canvas, PanelRegion const& region, HudState const& state) noexcept;

  // Exposed for tests: builds the text lines that would be drawn given
  // the current HudState. Returns empty when there is no metrics data.
  [[nodiscard]] static std::vector<std::string> build_lines(HudState const& state);
};

static_assert(HudPanel<MetricsPanel>);

}  // namespace gargoyle::hud
