#pragma once

// Compile-time decoder backend selection.
//
// One typedef per platform. VideoPipeline defaults its template parameter
// to SelectedDecoder so the wiring in main.cc is platform-agnostic.

#include "video/decoder/ffmpeg_decoder.h"

namespace gargoyle::video {

#if defined(__ANDROID__)
// Phase 12 will define MediaCodecDecoder; until then PC builds are the
// only configuration that produces a SelectedDecoder.
#error "Android decoder backend (MediaCodecDecoder) not yet implemented"
#else
using SelectedDecoder = FfmpegDecoder;
#endif

}  // namespace gargoyle::video
