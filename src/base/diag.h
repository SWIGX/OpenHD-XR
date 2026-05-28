#pragma once

// Diagnostic-gate helper: bundles env-flag check with a count-based
// throttle that the rendering and decoder hot paths use to keep diagnostic
// output sparse.

#include <cstdint>

#include "base/env.h"

namespace gargoyle::base {

class DiagGate {
 public:
  explicit DiagGate(char const* env_var) noexcept
      : enabled_{env_flag(env_var)} {}

  // Returns true when diagnostics are enabled AND the count falls on the
  // throttle: the first `first` invocations, then every `every`-th one.
  [[nodiscard]] bool should_log(std::uint64_t count, std::uint64_t first = 5, std::uint64_t every = 30) const noexcept {
    return enabled_ && (count <= first || count % every == 0);
  }

  [[nodiscard]] bool enabled() const noexcept {
    return enabled_;
  }

 private:
  bool enabled_;
};

}  // namespace gargoyle::base
