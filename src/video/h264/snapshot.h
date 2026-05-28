#pragma once

#include <cstdint>

namespace gargoyle::video::h264 {

// H.264 RTP depayloader counters. Live storage uses cache-isolated atomics;
// this plain struct is only the sampled value returned to metrics.
struct MetricsSnapshot {
  std::uint64_t rtp_packets = 0;
  std::uint64_t malformed_rtp_packets = 0;
  std::uint64_t rtp_sequence_gaps = 0;
  std::uint64_t malformed_payloads = 0;
  std::uint64_t unsupported_payloads = 0;
  std::uint64_t dropped_fragments = 0;
  std::uint64_t depayload_drops = 0;
  std::uint64_t nals_processed = 0;
  std::uint64_t access_units_emitted = 0;
  std::uint64_t access_units_dropped_before_config = 0;
  std::uint64_t access_units_dropped_pool_exhausted = 0;
  std::uint64_t access_units_dropped_overflow = 0;
};

}  // namespace gargoyle::video::h264
