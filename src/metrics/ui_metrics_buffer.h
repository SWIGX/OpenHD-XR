#pragma once

#include <array>
#include <cstdint>

#include "metrics/snapshot.h"

namespace gargoyle::metrics {

inline constexpr std::size_t kHUDGraphMaxBars = 100;  // 100 bars per graph for high-density vertical-segment layout

// Read-optimized buffer containing pre-calculated HUD details
struct UIMetricsBuffer {
  // Pre-formatted text lines for the three semantic groups
  // Group 1: Video Pipeline
  std::array<char, 64> video_line1{};
  std::array<char, 64> video_line2{};
  std::array<char, 64> video_line3{};

  // Group 2: Network & Link
  std::array<char, 64> net_line1{};
  std::array<char, 64> net_line2{};
  std::array<char, 64> net_line3{};

  // Group 3: Pipeline Stages
  std::array<char, 96> stage_line1{};
  std::array<char, 96> stage_line2{};
  std::array<char, 96> stage_line3{};

  // Latency Graph (raw milliseconds)
  std::array<float, kHUDGraphMaxBars> latency_history_ms{};
  std::size_t latency_bar_count = 0;

  // Network Graph (raw Kbps)
  std::array<float, kHUDGraphMaxBars> net_history_kbps{};
  std::size_t net_bar_count = 0;

  Snapshot snapshot;
  bool is_valid = false;
};

}  // namespace gargoyle::metrics
