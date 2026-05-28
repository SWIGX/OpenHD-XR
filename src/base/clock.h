#pragma once

#include <chrono>

namespace gargoyle::base {

using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

[[nodiscard]] inline TimePoint now() noexcept {
  return Clock::now();
}

}  // namespace gargoyle::base
