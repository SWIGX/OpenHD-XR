#pragma once

// Audio pipeline composer skeleton. Mirrors video::VideoPipeline.
//
// TODO: when audio is implemented:
//   - Pick the audio RTP port (separate from video - multiplexing not considered).
//   - Construct a UdpReceiver in main bound to that port whose handler
//     calls AudioPipeline::on_packet.
//   - Inside, route through e.g. opus::RtpDepayloader -> SelectedAudioDecoder
//     -> AudioFrame slot pulled by the audio output thread.
//   - Audio output (WASAPI on Windows, ALSA/PulseAudio on Linux,
//     OpenSL/AAudio on Android) is its own subsystem.

#include <memory>

#include "audio/audio_types.h"
#include "net/packet_view.h"

namespace gargoyle::audio {

class AudioPipeline {
 public:
  AudioPipeline() = default;
  ~AudioPipeline() = default;
  AudioPipeline(AudioPipeline const&) = delete;
  AudioPipeline& operator=(AudioPipeline const&) = delete;

  // Receive an RTP/Opus packet from the UDP layer. No-op skeleton.
  void on_packet(net::PacketView /*packet*/) noexcept {
    // TODO(owner-boundary): route through opus::RtpDepayloader::submit_packet.
  }

  // Drain the latest decoded frame for playback.
  // Skeleton always returns nullptr.
  [[nodiscard]] std::unique_ptr<AudioFrame> take_latest_frame() noexcept {
    return {};
  }
};

}  // namespace gargoyle::audio
