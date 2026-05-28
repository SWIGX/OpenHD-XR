#pragma once

#include <cstdint>

namespace gargoyle::video::decoder {

// Decoder-owned counters and state. Queue depth/capacity are intentionally
// excluded from regular metrics because they require queue introspection and
// do not belong in the low-latency latest-frame path.
struct MetricsSnapshot {
  std::uint64_t configure_failures = 0;
  std::uint64_t submit_accepted = 0;
  std::uint64_t submit_full = 0;
  std::uint64_t submit_failures = 0;
  std::uint64_t decoded_frames = 0;
  std::uint64_t decode_failures = 0;
  std::uint64_t frame_overwrites = 0;
  bool configured = false;
  bool failed = false;
};

}  // namespace gargoyle::video::decoder
