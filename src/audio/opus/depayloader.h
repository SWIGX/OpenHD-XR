#pragma once

// Opus over RTP depayloader skeleton (RFC 7587). Not yet implemented.
//
// Unlike H.264, Opus packetization over RTP:
// each RTP payload is one Opus frame (typically 20ms).
// No fragmentation, no aggregation, no parameter sets
// - the decoder is configured by the SDP negotiation (sample rate / channel count),
// not by in-stream metadata.
//
// When wiring this:
//   template <AudioFrameSink S>
//   class RtpDepayloader {
//    public:
//     explicit RtpDepayloader(S sink) noexcept;
//     void submit_packet(span<byte const> packet, ReceiveTimestamp now) noexcept;
//   };
//
// submit_packet does:
//   1. rtp::parse_header(packet, malformed_counter)
//   2. (skip - no codec-specific assembly needed)
//   3. emit EncodedAudio{header.payload, header.timestamp, now} to sink_

#include "audio/audio_types.h"

namespace gargoyle::audio::opus {

// TODO(rfc7587): implement.
template <typename Sink>
class RtpDepayloader;

}  // namespace gargoyle::audio::opus
