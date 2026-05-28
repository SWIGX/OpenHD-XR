#pragma once

#include <cstdint>

#include "video/video_types.h"

namespace gargoyle::video {

// Presented-frame latency record. Drops are not represented here; the
// subsystem that drops work owns the corresponding counter.
struct FrameTrace {
  std::uint64_t frame_id = 0;
  std::uint32_t rtp_timestamp = 0;
  FrameTimestamps stamps{};
};

}  // namespace gargoyle::video
