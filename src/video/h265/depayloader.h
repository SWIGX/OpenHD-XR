#pragma once

// H.265 (HEVC) RTP depayloader skeleton (RFC 7798). Not yet implemented.
//
// When the time comes, mirror the structure of h264::H264RtpDepayloader:
//   - RTP sequence tracking
//   - Aggregation Packets (AP, payload type 48)
//   - Fragmentation Units (FU, payload type 49)
//   - VPS (32) / SPS (33) / PPS (34) capture into DecoderConfig
//   - Access-unit assembly with the same flush-on-timestamp-or-marker rule
//
// The H.265 NAL unit header is two bytes; nal_unit_type is bits 1-6 of
// byte 0: (byte_value(b) >> 1U) & 0x3fU. Layout differs enough from H.264
// that no shared NalHeader abstraction is warranted.
//
// CLI gates --video-codec h265 upstream until this lands.

#include "video/video_types.h"

namespace gargoyle::video::h265 {

// TODO(rfc7798): implement. Placeholder so callers can forward-declare.
template <AccessUnitSink S>
class H265RtpDepayloader;

}  // namespace gargoyle::video::h265
