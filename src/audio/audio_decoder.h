#pragma once

// Audio decoder concept skeleton. Mirrors video::VideoDecoder; consumes
// EncodedAudio by rvalue reference, produces AudioFrame.
//
// No implementation exists yet. When wiring Opus, add an OpusDecoder
// class satisfying this concept and wire SelectedAudioDecoder for the
// platform (libopus on PC, MediaCodec on Android, etc.).

#include <concepts>
#include <memory>
#include <utility>

#include "audio/audio_types.h"

namespace gargoyle::audio {

template <typename T>
concept AudioDecoder = requires(T d, EncodedAudio au) {
  // clang-format off
  { d.submit(std::move(au)) }   -> std::same_as<bool>;
  { d.take_latest_frame() }     -> std::same_as<std::unique_ptr<AudioFrame>>;
  { d.flush() }                 -> std::same_as<void>;
  { d.shutdown() }              -> std::same_as<void>;
  // clang-format on
};

}  // namespace gargoyle::audio
