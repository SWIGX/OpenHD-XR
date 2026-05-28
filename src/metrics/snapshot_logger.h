#pragma once

#include "metrics/snapshot.h"

namespace gargoyle::metrics {

class SnapshotLogger {
 public:
  static void publish(Snapshot const& snapshot) noexcept;
};

}  // namespace gargoyle::metrics
