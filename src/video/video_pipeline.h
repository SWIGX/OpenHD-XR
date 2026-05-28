#pragma once

// Owns the complete video receive-to-frame path:
//   UdpReceiver -> codec RTP depayloader -> decoder -> latest decoded frame
//
// Depayloader and decoder are compile-time parameters, so the hot path
// stays monomorphic while still allowing codec/decoder swaps at startup.

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

#include "base/clock.h"
#include "base/log.h"
#include "net/packet_view.h"
#include "net/udp_receiver.h"
#include "video/codec.h"
#include "video/decoder/decoder.h"
#include "video/decoder/decoder_select.h"
#include "video/h264/depayloader.h"
#include "video/snapshot.h"
#include "video/video_types.h"

namespace gargoyle::video {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

template <VideoDecoder D = SelectedDecoder, template <class> class RtpDepayloaderT = h264::H264RtpDepayloader>
class VideoPipeline {
 public:
  explicit VideoPipeline(Codec /*codec*/)
      : depayloader_{AccessUnitDispatcher{this}},
        receiver_{PacketDispatcher{this}} {}

  ~VideoPipeline() {
    stop();
    decoder_.shutdown();
  }

  VideoPipeline(VideoPipeline const&) = delete;
  VideoPipeline& operator=(VideoPipeline const&) = delete;
  VideoPipeline(VideoPipeline&&) = delete;
  VideoPipeline& operator=(VideoPipeline&&) = delete;

  [[nodiscard]] bool start(std::uint16_t port) {
    return receiver_.start(port);
  }

  void stop() {
    receiver_.stop();
  }

  [[nodiscard]] std::optional<DecodedFrame> take_latest_frame() noexcept {
    return decoder_.take_latest_frame();
  }

  [[nodiscard]] MetricsSnapshot snapshot() const noexcept {
    return MetricsSnapshot{
        .network = receiver_.snapshot(),
        .stream = depayloader_.snapshot(),
        .decoder = decoder_.snapshot(),
    };
  }

 private:
  void on_packet(net::PacketView packet) noexcept {
    depayloader_.submit_packet(packet);
  }

  void on_access_unit(AccessUnit au) noexcept {
    if (decoder_failed_.load(std::memory_order_relaxed)) {
      return;
    }

    if (!decoder_configured_.load(std::memory_order_relaxed)) {
      if (auto cfg = depayloader_.get_config(); cfg.has_value()) {
        GG_INFO("pipeline: parameter sets ready, configuring decoder");
        if (!decoder_.configure(*cfg)) {
          GG_ERROR("pipeline: decoder configuration failed");
          decoder_failed_.store(true, std::memory_order_release);
          return;
        }
        decoder_configured_.store(true, std::memory_order_release);
        GG_INFO("pipeline: decoder configured");
      } else {
        return;
      }
    }

    au.stamps.decoder_enqueue = base::now();
    switch (decoder_.submit(std::move(au))) {
      case DecoderSubmitResult::Accepted:
      case DecoderSubmitResult::Dropped: return;
      case DecoderSubmitResult::Failed: decoder_failed_.store(true, std::memory_order_release); return;
    }
  }

  struct AccessUnitDispatcher {
    VideoPipeline* self = nullptr;

    void operator()(AccessUnit au) noexcept {
      self->on_access_unit(std::move(au));
    }
  };

  struct PacketDispatcher {
    VideoPipeline* self = nullptr;

    // intentionally copy-by-value
    void operator()(net::PacketView packet) const noexcept {
      self->on_packet(packet);
    }
  };

  D decoder_{};
  RtpDepayloaderT<AccessUnitDispatcher> depayloader_;
  net::UdpReceiver<PacketDispatcher> receiver_;

  std::atomic<bool> decoder_configured_{false};
  std::atomic<bool> decoder_failed_{false};
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace gargoyle::video
