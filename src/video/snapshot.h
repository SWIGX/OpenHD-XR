#pragma once

#include "net/snapshot.h"
#include "video/decoder/snapshot.h"
#include "video/h264/snapshot.h"

namespace gargoyle::video {

// Aggregate snapshot of the video receive-to-frame subsystem.
struct MetricsSnapshot {
  net::MetricsSnapshot network{};
  h264::MetricsSnapshot stream{};
  decoder::MetricsSnapshot decoder{};
};

}  // namespace gargoyle::video
