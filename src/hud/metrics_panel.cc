#include "hud/metrics_panel.h"

#include <spdlog/fmt/fmt.h>

#include <algorithm>

#include "hud/metrics_panel_model.h"

namespace gargoyle::hud {

std::vector<std::string> MetricsPanel::build_lines(HudState const& state) {
  if (state.metrics_panel == nullptr) {
    return {};
  }

  auto const* buffer = state.metrics_panel->acquire_latest();
  if (buffer == nullptr || !buffer->is_valid) {
    return {};
  }

  std::vector<std::string> lines;
  lines.reserve(9);

  lines.emplace_back();
  lines.emplace_back(buffer->video_line2.data());
  lines.emplace_back(buffer->video_line3.data());
  lines.emplace_back(buffer->net_line1.data());
  lines.emplace_back(buffer->net_line2.data());
  lines.emplace_back(buffer->net_line3.data());
  lines.emplace_back(buffer->stage_line1.data());
  if (buffer->stage_line2[0] != '\0') {
    lines.emplace_back();
    lines.emplace_back();
  }

  return lines;
}

void MetricsPanel::render(Canvas& canvas, PanelRegion const& region, HudState const& state) noexcept {
  if (state.metrics_panel == nullptr) {
    return;
  }

  // Acquire latest pre-calculated buffer (O(1), lock-free pointer swap)
  auto const* buffer = state.metrics_panel->acquire_latest();
  if (buffer == nullptr || !buffer->is_valid) {
    return;
  }

  int constexpr line_height = 16;  // Elegant line height with comfortable spacing
  int constexpr margin = 8;
  int constexpr panel_h = MetricsPanel::kPanelHeight;

  // 1. Draw a beautiful dark glassmorphism background
  canvas.fill_rect({region.x, region.y, region.width, panel_h}, {12, 16, 22, 220});
  canvas.fill_rect({region.x, region.y, region.width, 2}, {72, 180, 220, 255});                // Cyan top border
  canvas.fill_rect({region.x, region.y + panel_h - 2, region.width, 2}, {72, 180, 220, 150});  // Cyan bottom border

  // 2. Draw 3-Column Symmetrical Layout (Symmetrically distributed: 31px margins and gaps, 300px columns)
  int const col1_x = region.x + 31;   // x = 31
  int const col2_x = region.x + 362;  // x = 362
  int const col3_x = region.x + 693;  // x = 693

  // A. Column 1: VIDEO PERFORMANCE & PIPELINE STATISTICS
  int y = region.y + margin;
  canvas.draw_text({col1_x, y}, "--- VIDEO PERFORMANCE ---", {180, 200, 224, 255}, 1);
  y += line_height;
  canvas.draw_text({col1_x, y}, buffer->video_line1.data(), {72, 180, 220, 255}, 1);
  y += line_height;
  canvas.draw_text({col1_x, y}, buffer->video_line2.data(), {224, 246, 255, 255}, 1);
  y += line_height;
  canvas.draw_text({col1_x, y}, buffer->video_line3.data(), {255, 180, 72, 255}, 1);

  // B. Column 2: NETWORK & TELEMETRY LINKS HEALTH
  y = region.y + margin;
  canvas.draw_text({col2_x, y}, "--- NETWORKS & LINKS ---", {180, 200, 224, 255}, 1);
  y += line_height;
  canvas.draw_text({col2_x, y}, buffer->net_line1.data(), {72, 180, 220, 255}, 1);
  y += line_height;
  canvas.draw_text({col2_x, y}, buffer->net_line2.data(), {224, 246, 255, 255}, 1);
  y += line_height;
  canvas.draw_text({col2_x, y}, buffer->net_line3.data(), {180, 224, 255, 255}, 1);

  // C. Column 3: HARDWARE PIPELINE DELAYS BREAKDOWN
  y = region.y + margin;
  canvas.draw_text({col3_x, y}, "--- PIPELINE DELAYS ---", {180, 200, 224, 255}, 1);
  y += line_height;
  canvas.draw_text({col3_x, y}, buffer->stage_line1.data(), {180, 224, 255, 255}, 1);
  y += line_height;
  if (buffer->stage_line2[0] != '\0') {
    canvas.draw_text({col3_x, y}, buffer->stage_line2.data(), {180, 224, 255, 255}, 1);
  }
  y += line_height;
  if (buffer->stage_line3[0] != '\0') {
    canvas.draw_text({col3_x, y}, buffer->stage_line3.data(), {180, 224, 255, 255}, 1);
  }

  // Draw horizontal dividing line between the text statistics and the direct sparklines (perfectly aligned to the
  // graphs' boundaries)
  canvas.fill_rect({region.x + 31, region.y + 76, 962, 1}, {72, 180, 220, 60});

  // 3. Draw Symmetrical Related Direct Sparklines (Directly aligned under their respective text)
  int const graph_y = region.y + 137;
  int constexpr max_bar_h = 45;  // Sleek vertical bar heights perfectly matching direct spacing

  // A. GRAPH 1: LATENCY HISTORY (Sits directly beneath Column 1, width = 300px!)
  int const graph1_x = col1_x;
  canvas.draw_text({graph1_x, region.y + 84}, "LATENCY PROFILE", {255, 180, 72, 255}, 1);

  // Compute max latency dynamically in history window to annotate graph
  float max_lat = 0.0f;
  for (std::size_t i = 0; i < buffer->latency_bar_count; ++i) {
    if (buffer->latency_history_ms[i] > max_lat) {
      max_lat = buffer->latency_history_ms[i];
    }
  }
  char max_lat_str[16];
  std::snprintf(max_lat_str, sizeof(max_lat_str), "MAX: %.1fms", max_lat);
  canvas.draw_text({graph1_x + 230, region.y + 84}, max_lat_str, {255, 180, 72, 180}, 1);

  // Latency grid threshold line at 15ms (height = 45 * 15/20 = 34px)
  int const lat_grid_y = graph_y - 34;
  canvas.fill_rect({graph1_x, lat_grid_y, 300, 1}, {255, 180, 72, 40});

  for (std::size_t i = 0; i < buffer->latency_bar_count; ++i) {
    double const normalized = std::clamp(static_cast<double>(buffer->latency_history_ms[i]) / 20.0, 0.0, 1.0);
    int const bar_h = static_cast<int>(normalized * max_bar_h);
    int const bar_x = graph1_x + static_cast<int>(i) * 3;  // 2px width + 1px spacing
    int const bar_y = graph_y - bar_h;

    Rgba color{72, 180, 220, 220};  // Cyan
    if (bar_h > 34) {
      color = {255, 100, 72, 240};  // Red Alert (>15ms)
    } else if (bar_h > 22) {
      color = {255, 180, 72, 230};  // Orange (Moderate >10ms)
    }

    canvas.fill_rect({bar_x, bar_y, 2, bar_h}, color);
  }

  // B. GRAPH 2: KBPS THROUGHPUT (Sits directly beneath Column 2, width = 300px!)
  int const graph2_x = col2_x;
  canvas.draw_text({graph2_x, region.y + 84}, "KBPS THROUGHPUT", {72, 180, 220, 255}, 1);

  // Compute peak Kbps dynamically to scale the chart relative to peak (Auto-Scaling)
  float peak_kbps = 100.0f;  // Minimum baseline scale of 100.0 Kbps to avoid division by zero
  for (std::size_t i = 0; i < buffer->net_bar_count; ++i) {
    if (buffer->net_history_kbps[i] > peak_kbps) {
      peak_kbps = buffer->net_history_kbps[i];
    }
  }
  char peak_net_str[16];
  std::snprintf(peak_net_str, sizeof(peak_net_str), "PEAK: %.0fK", peak_kbps);
  canvas.draw_text({graph2_x + 230, region.y + 84}, peak_net_str, {72, 180, 220, 180}, 1);

  // Dynamic Network grid threshold line at 50% of the active peak
  int const net_grid_y = graph_y - max_bar_h / 2;
  canvas.fill_rect({graph2_x, net_grid_y, 300, 1}, {72, 180, 220, 40});

  for (std::size_t i = 0; i < buffer->net_bar_count; ++i) {
    double const normalized = std::clamp(static_cast<double>(buffer->net_history_kbps[i]) / peak_kbps, 0.0, 1.0);
    int const bar_h = static_cast<int>(normalized * max_bar_h);
    int const bar_x = graph2_x + static_cast<int>(i) * 3;  // 2px width + 1px spacing
    int const bar_y = graph_y - bar_h;

    // Draw in clean network-cyan color
    canvas.fill_rect({bar_x, bar_y, 2, bar_h}, {72, 180, 220, 220});
  }

  // C. BARCHART 3: REAL-TIME LATENCY BOTTLENECK ANALYSIS (Sits directly beneath Column 3, width = 300px!)
  int const graph3_x = col3_x;
  canvas.draw_text({graph3_x, region.y + 84}, "BOTTLENECK ANALYSIS", {72, 180, 220, 255}, 1);

  auto const& latency = buffer->snapshot.frame_latency;
  if (latency.samples > 0 && latency.latest_stage_durations.has_value()) {
    auto const& d = *latency.latest_stage_durations;
    double const net_ms = d.packet_receive_ms + d.depayload_ms + d.decoder_submit_ms;
    double const dec_ms = d.decoder_queue_ms + d.decoder_start_ms + d.decode_ms + d.decoder_output_ms;
    double const ren_ms = d.render_queue_ms + d.render_ms + d.present_ms;
    double total_ms = net_ms + dec_ms + ren_ms;
    if (total_ms <= 0.0) {
      total_ms = 1.0;
    }

    auto const net_w = static_cast<int>((net_ms / total_ms) * 300.0);
    auto const dec_w = static_cast<int>((dec_ms / total_ms) * 300.0);
    int const ren_w = std::clamp(300 - net_w - dec_w, 0, 300);

    // Draw visually stacked bottleneck segments
    int const bar_y = region.y + 107;
    int const bar_h = 16;
    if (net_w > 0) {
      canvas.fill_rect({graph3_x, bar_y, net_w, bar_h}, {100, 220, 100, 200});  // Net Prep (Green)
    }
    if (dec_w > 0) {
      canvas.fill_rect({graph3_x + net_w, bar_y, dec_w, bar_h}, {255, 180, 72, 210});  // Decoder (Orange)
    }
    if (ren_w > 0) {
      canvas.fill_rect({graph3_x + net_w + dec_w, bar_y, ren_w, bar_h}, {72, 180, 220, 200});  // Renderer (Cyan)
    }

    // Print text legend centered underneath the stacked progress bar
    auto const net_pct = static_cast<int>((net_ms / total_ms) * 100.0);
    auto const dec_pct = static_cast<int>((dec_ms / total_ms) * 100.0);
    int const ren_pct = std::clamp(100 - net_pct - dec_pct, 0, 100);

    char legend_str[64];
    std::snprintf(legend_str, sizeof(legend_str), "NET: %d%% | DEC: %d%% | REN: %d%%", net_pct, dec_pct, ren_pct);
    canvas.draw_text({graph3_x, region.y + 131}, legend_str, {180, 200, 224, 255}, 1);
  } else {
    canvas.draw_text({graph3_x, region.y + 107}, "AWAITING FRAME DATA...", {180, 200, 224, 150}, 1);
  }
}

}  // namespace gargoyle::hud
