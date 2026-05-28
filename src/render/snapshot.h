#pragma once

#include <cstdint>

namespace gargoyle::render {

struct MetricsSnapshot {
  std::uint64_t frames_submitted = 0;
  std::uint64_t frames_presented = 0;
  std::uint64_t texture_update_failures = 0;
  std::uint64_t present_calls = 0;
};

}  // namespace gargoyle::render
