#pragma once

// Compile-time decoder backend contract.
//
// One implementation per build is selected via decoder/decoder_select.h's
// SelectedDecoder typedef (FfmpegDecoder on PC, MediaCodecDecoder on
// Android in v2). No virtuals, no std::function: the slot lives inside
// the implementation, and the consumer pulls.
//
// submit() takes an AccessUnit by rvalue reference: the depayloader
// produces a fresh, owned byte buffer per AU and the decoder takes
// ownership without copying.
//
#include <concepts>
#include <memory>
#include <optional>
#include <utility>

#include "video/decoder/snapshot.h"
#include "video/video_types.h"

namespace gargoyle::video {

template <typename T>
concept VideoDecoder = requires(T d, DecoderConfig const& cfg, AccessUnit au) {
  { d.configure(cfg) } -> std::same_as<bool>;
  { d.submit(std::move(au)) } -> std::same_as<DecoderSubmitResult>;
  { d.take_latest_frame() } -> std::same_as<std::optional<DecodedFrame>>;
  { d.snapshot() } -> std::same_as<decoder::MetricsSnapshot>;
  { d.flush() } -> std::same_as<void>;
  { d.shutdown() } -> std::same_as<void>;
};

}  // namespace gargoyle::video
