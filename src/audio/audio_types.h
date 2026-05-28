#pragma once

// Audio pipeline plain-data types. Skeleton; not consumed by any code
// today. Mirrors the shape of video::AccessUnit / video::DecodedFrame.
//
// An example pipeline is:
//   UDP -> rtp::parse_header -> opus::RtpDepayloader::submit_packet
//      -> AudioFrame (or an EncodedAudio) -> OpusDecoder
//      -> AudioFrame (PCM) -> WASAPI/PulseAudio/SDL3 output
//
// For RFC 7587 Opus over RTP each RTP payload is one Opus packet.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "base/clock.h"

namespace gargoyle::audio {

// One compressed audio packet (e.g. one Opus frame). The RTP depayloader
// emits this; the decoder consumes it.
struct EncodedAudio {
  std::vector<std::byte> bytes;
  std::uint32_t rtp_timestamp = 0;
  base::TimePoint receive_time{};
};

// One decoded audio frame in interleaved PCM. Sample rate and channel
// count are reported by the decoder per Opus packet (Opus supports
// per-packet rate/channel changes; treat them as authoritative on each
// frame).
struct AudioFrame {
  std::uint64_t frame_id = 0;
  int sample_rate = 0;
  int channels = 0;
  std::vector<float> pcm;  // interleaved [s0_c0, s0_c1, s1_c0, ...]
  base::TimePoint receive_time{};
  std::chrono::steady_clock::time_point decoded_time{};
};

}  // namespace gargoyle::audio
