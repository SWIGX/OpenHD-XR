#pragma once

#include <cstddef>

#include "metrics/sample_channel.h"
#include "video/frame_trace.h"

namespace gargoyle::metrics {

inline constexpr std::size_t kFrameTraceSampleCapacity = 512;

// Publish-only endpoint for the frame-trace channel. Producers hold this by
// value; the channel itself lives next to the metrics owner.
using FrameTracePublisher = SampleChannel<video::FrameTrace, kFrameTraceSampleCapacity>::Publisher;

}  // namespace gargoyle::metrics
