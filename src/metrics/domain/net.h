#pragma once

#include "net/snapshot.h"

namespace gargoyle::metrics {

struct NetworkRates {
  double packets_per_second = 0.0;
  double mbps = 0.0;
};

// Converts two raw counter snapshots into interval rates.
[[nodiscard]] inline NetworkRates compute_rates(net::MetricsSnapshot const& current,
                                                net::MetricsSnapshot const& previous,
                                                double interval_seconds) noexcept {
  NetworkRates out{};
  if (interval_seconds <= 0.0) {
    return out;
  }
  out.packets_per_second = static_cast<double>(current.packets - previous.packets) / interval_seconds;
  out.mbps = static_cast<double>(current.bytes - previous.bytes) * 8.0 / 1'000'000.0 / interval_seconds;
  return out;
}

}  // namespace gargoyle::metrics
