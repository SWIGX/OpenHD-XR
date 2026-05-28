#define GG_LOG_CONTEXT "video"
#include "video/decoder/ffmpeg_decoder.h"

#include <atomic>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "base/blocking_spsc_queue.h"
#include "base/cache_isolated_atomic.h"
#include "base/clock.h"
#include "base/diag.h"
#include "base/log.h"
#include "base/spsc_ring.h"

#if defined(GARGOYLE_HAS_FFMPEG)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>
}
#if defined(_WIN32)
#include <libavutil/hwcontext_d3d11va.h>
#elif defined(__linux__)
#include <libavutil/hwcontext_vaapi.h>
#endif
#endif

namespace gargoyle::video {

namespace {

#if defined(GARGOYLE_HAS_FFMPEG)
std::string ffmpeg_error(const int err) {
  char buf[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(err, buf, sizeof(buf));
  return std::string{buf};
}

AVCodecID to_av_codec_id(Codec const codec) noexcept {
  switch (codec) {
    case Codec::H264: return AV_CODEC_ID_H264;
    case Codec::H265: return AV_CODEC_ID_HEVC;
  }
  return AV_CODEC_ID_NONE;
}

AVHWDeviceType platform_hw_device_type() noexcept {
#if defined(_WIN32)
  return AV_HWDEVICE_TYPE_D3D11VA;
#elif defined(__linux__)
  return AV_HWDEVICE_TYPE_VAAPI;
#else
  return AV_HWDEVICE_TYPE_NONE;
#endif
}

VideoPixelFormat to_video_pixel_format(AVPixelFormat const fmt) noexcept {
  switch (fmt) {
    case AV_PIX_FMT_D3D11: return VideoPixelFormat::D3D11;
    case AV_PIX_FMT_VAAPI: return VideoPixelFormat::Vaapi;
    case AV_PIX_FMT_NV12: return VideoPixelFormat::Nv12;
    case AV_PIX_FMT_RGBA: return VideoPixelFormat::Rgba;
    default: return VideoPixelFormat::Unknown;
  }
}

base::DiagGate const& handoff_gate() noexcept {
  static base::DiagGate const gate{"GARGOYLE_FRAME_HANDOFF_DIAG"};
  return gate;
}

// TODO: vector here - necessary?
void append_annexb(std::vector<std::byte>& out, std::span<std::byte const> nal) {
  out.push_back(std::byte{0x00});
  out.push_back(std::byte{0x00});
  out.push_back(std::byte{0x00});
  out.push_back(std::byte{0x01});
  out.insert(out.end(), nal.begin(), nal.end());
}

// TODO: vector here - necessary?
std::vector<std::byte> build_extradata(DecoderConfig const& cfg) {
  std::vector<std::byte> out;
  if (cfg.codec == Codec::H264) {
    append_annexb(out, cfg.h264_sps);
    append_annexb(out, cfg.h264_pps);
  } else {
    append_annexb(out, cfg.h265_vps);
    append_annexb(out, cfg.h265_sps);
    append_annexb(out, cfg.h265_pps);
  }
  return out;
}

struct AvBufferDeleter {
  void operator()(AVBufferRef* ref) const noexcept {
    if (ref)
      av_buffer_unref(&ref);
  }
};

struct AvCodecCtxDeleter {
  void operator()(AVCodecContext* ctx) const noexcept {
    if (ctx)
      avcodec_free_context(&ctx);
  }
};

struct AvFrameDeleter {
  void operator()(AVFrame* f) const noexcept {
    if (f)
      av_frame_free(&f);
  }
};

struct AvPacketDeleter {
  void operator()(AVPacket* p) const noexcept {
    if (p)
      av_packet_free(&p);
  }
};

using AvBufferPtr = std::unique_ptr<AVBufferRef, AvBufferDeleter>;
using AvCodecCtx = std::unique_ptr<AVCodecContext, AvCodecCtxDeleter>;
using AvFramePtr = std::unique_ptr<AVFrame, AvFrameDeleter>;
using AvPacketPtr = std::unique_ptr<AVPacket, AvPacketDeleter>;

inline constexpr std::uint32_t kDecodedFrameSlotCount = 8;
inline constexpr std::uint32_t kInvalidDecodedFrameSlot = 0xffffffffu;
static_assert(kAccessUnitBufferPaddingBytes >= AV_INPUT_BUFFER_PADDING_SIZE);

void release_access_unit_buffer(void* opaque, std::uint8_t* /*data*/) noexcept {
  auto* slot = static_cast<AccessUnitBuffer::Slot*>(opaque);
  AccessUnitBuffer::release_slot(slot);
}
#endif  // GARGOYLE_HAS_FFMPEG

}  // namespace

#if defined(GARGOYLE_HAS_FFMPEG)

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

struct FfmpegDecoder::Impl {
  AvCodecCtx codec_ctx;
  AvBufferPtr hw_device_ctx;
  AvPacketPtr packet;
  AVPixelFormat hw_pixel_format = AV_PIX_FMT_NONE;
  Codec codec = Codec::H264;
  std::atomic<bool> configured{false};
  std::atomic<bool> failed{false};

  // SPSC ring between the producer (VideoPipeline on the UDP recv thread) and
  // the pump consumer (this->pump_thread). Capacity 64 absorbs short
  // bursts without allocating; on overflow try_push returns Full and submit()
  // records the decoder-owned drop counter.
  std::unique_ptr<base::BlockingSpscQueue<AccessUnit, 64>> queue;
  // Guards the `queue` pointer's lifetime only during start/stop. It is
  // not sampled by metrics and is not held across hot-path try_push/wait_pop.
  std::mutex queue_mutex;
  std::thread pump_thread;
  std::atomic<bool> pump_running{false};
  std::atomic<bool> pump_failed{false};

  // Cache-line isolated decoder-thread counters sampled by snapshot().
  struct Counters {
    base::CacheIsolatedAtomicU64 configure_failures;
    base::CacheIsolatedAtomicU64 submit_accepted;
    base::CacheIsolatedAtomicU64 submit_full;
    base::CacheIsolatedAtomicU64 submit_failures;
    base::CacheIsolatedAtomicU64 decoded_frames;
    base::CacheIsolatedAtomicU64 decode_failures;
    base::CacheIsolatedAtomicU64 frame_overwrites;
  };

  Counters counters;

  std::uint64_t next_frame_id = 1;
  // The most recently submitted AU's metadata, copied onto each DecodedFrame
  // produced by avcodec_receive_frame in drain_frames(). With the
  // AV_CODEC_FLAG_LOW_DELAY flag set there is generally a 1:1 AU->frame
  // correspondence, so the latest AU is the right source of truth.
  AccessUnit current_au{};

  // Preallocated decoded-frame slot. The AVFrame is reused across decodes;
  // av_frame_unref clears its references without freeing the AVFrame struct.
  // The decoded metadata (timestamps, hardware handle) lives here until the
  // renderer takes a lease via shared_ptr in take().
  struct Slot {
    AvFramePtr frame;
    DecodedFrame decoded{};
    std::atomic<bool> in_use{false};
  };

  // Pool wrapped in shared_ptr so it can outlive Impl when a lease deleter
  // still holds a reference (e.g., a renderer holding the frame after the
  // decoder has been destroyed). Release only unrefs the AVFrame and clears
  // the in_use flag; no decoder state is touched, so it stays safe at any
  // point post-shutdown.
  struct SlotPool {
    std::array<Slot, kDecodedFrameSlotCount> slots{};

    void release(std::uint32_t index) noexcept {
      if (index >= slots.size()) {
        return;
      }
      auto& s = slots[index];
      if (s.frame) {
        av_frame_unref(s.frame.get());
      }
      s.decoded = {};
      s.in_use.store(false, std::memory_order_release);
    }
  };

  std::shared_ptr<SlotPool> slot_pool = std::make_shared<SlotPool>();
  // Capacity 8 == usable 7. Push-full is impossible by construction: with 8
  // unique slot indices and at most 1 Writing on the producer at any time,
  // the producer's prior acquire would have failed before a 9th index could
  // be pushed.
  base::SpscRing<std::uint32_t, 8> ready_slots;
  // Scratch frame the decoder receives into when all slots are held by the
  // renderer. Output is unref'd immediately and the AU is counted as
  // overwritten; the pump itself keeps running so FFmpeg state stays valid.
  AvFramePtr drop_frame;
  std::uint64_t published_frames = 0;
  std::uint64_t taken_frames = 0;
  std::uint64_t empty_takes = 0;
  std::uint64_t overwritten_frames = 0;
  std::uint64_t decode_failures_logged = 0;

  // One-shot diagnostic latches.
  bool first_frame_format_logged = false;
  bool non_hw_format_logged = false;

  // Throttled WARN for dropped AUs/frames. A burst of packet loss on the
  // radio link can produce many decode errors; logging every one would
  // flood the log and stall the decode thread on I/O. Log the first few
  // then every 120th, with a running total.
  void log_decode_drop(char const* where, std::uint32_t rtp_timestamp, int err) noexcept {
    ++decode_failures_logged;
    counters.decode_failures.increment();
    if (decode_failures_logged <= 10 || decode_failures_logged % 120 == 0) {
      GG_WARN("decoder failed AU at {} (rtp={}, total_failures={}): {}",
              where,
              rtp_timestamp,
              decode_failures_logged,
              ffmpeg_error(err));
    }
  }

  static AVPixelFormat select_hw_format(AVCodecContext* ctx, AVPixelFormat const* formats) {
    auto const* self = static_cast<Impl*>(ctx->opaque);
    std::string offered;
    offered.reserve(64);
    for (auto const* p = formats; *p != AV_PIX_FMT_NONE; ++p) {
      if (!offered.empty())
        offered += ", ";
      offered += av_get_pix_fmt_name(*p);
    }
    GG_INFO("select_hw_format: requested={}, offered=[{}]", av_get_pix_fmt_name(self->hw_pixel_format), offered);
    for (auto const* p = formats; *p != AV_PIX_FMT_NONE; ++p) {
      if (*p == self->hw_pixel_format)
        return *p;
    }
    GG_WARN("select_hw_format: requested format not offered, falling back to {}", av_get_pix_fmt_name(formats[0]));
    return formats[0];
  }

  // Reserves the first Free slot for the producer to decode into. Returns the
  // slot index, or kInvalidDecodedFrameSlot if all slots are held downstream
  // (renderer hasn't released them yet).
  [[nodiscard]] std::uint32_t acquire_frame_slot() noexcept {
    auto& slots = slot_pool->slots;
    for (std::uint32_t i = 0; i < slots.size(); ++i) {
      bool expected = false;
      if (slots[i].in_use.compare_exchange_strong(
              expected, true, std::memory_order_acquire, std::memory_order_relaxed)) {
        if (!slots[i].frame) {
          slots[i].frame.reset(av_frame_alloc());
          if (!slots[i].frame) {
            slots[i].in_use.store(false, std::memory_order_release);
            return kInvalidDecodedFrameSlot;
          }
        }
        av_frame_unref(slots[i].frame.get());
        return i;
      }
    }
    return kInvalidDecodedFrameSlot;
  }

  // Scratch target for when no slot is available; output is discarded.
  [[nodiscard]] AVFrame* receive_target_for_drop() noexcept {
    if (!drop_frame) {
      drop_frame.reset(av_frame_alloc());
    }
    if (drop_frame) {
      av_frame_unref(drop_frame.get());
    }
    return drop_frame.get();
  }

  // Builds the lease handed back to the renderer. The deleter captures a
  // shared_ptr copy of the pool so the slot can be safely released even if
  // the decoder has already been destroyed.
  [[nodiscard]] FrameLease make_lease(std::uint32_t slot_index) noexcept {
    auto pool_ref = slot_pool;
    return FrameLease{
        static_cast<void*>(&pool_ref->slots[slot_index]),
        [pool_ref, slot_index](void*) noexcept { pool_ref->release(slot_index); }};
  }

  void publish(std::uint32_t slot_index) noexcept {
    auto& slot = slot_pool->slots[slot_index];
    ++published_frames;
    [[maybe_unused]] auto const push_result = ready_slots.try_push(slot_index);
    // Invariant: ring usable capacity (7) >= max in-flight Ready (7), so
    // try_push always succeeds. If acquire_frame_slot can't find a Free slot
    // the producer drops to drop_frame and never gets here.
    if (handoff_gate().should_log(published_frames, 10, 30)) {
      void* texture = nullptr;
      std::uint32_t array_slice = 0;
#if defined(_WIN32)
      if (auto const* handle = std::get_if<D3D11FrameHandle>(&slot.decoded.hardware_handle)) {
        texture = handle->texture;
        array_slice = handle->array_slice;
      }
#endif
      GG_DEBUG("ffmpeg_handoff: publish={} frame={} rtp={} texture={} "
               "slice={} total_overwritten={}",
               published_frames,
               slot.decoded.frame_id,
               slot.decoded.rtp_timestamp,
               texture,
               array_slice,
               overwritten_frames);
    }
  }

  std::optional<DecodedFrame> take() noexcept {
    auto& pool = *slot_pool;
    // Drain to the newest ready index, releasing skipped slots immediately.
    // The ring is FIFO; "latest" semantics are reconstructed here.
    std::optional<std::uint32_t> latest;
    while (auto slot_index = ready_slots.try_pop()) {
      if (latest.has_value()) {
        pool.release(*latest);
        ++overwritten_frames;
        counters.frame_overwrites.increment();
      }
      latest = *slot_index;
    }
    if (!latest.has_value()) {
      ++empty_takes;
      if (handoff_gate().should_log(empty_takes, 5, 3000)) {
        GG_DEBUG("ffmpeg_handoff: empty_take={} published={} taken={} "
                 "overwritten={}",
                 empty_takes,
                 published_frames,
                 taken_frames,
                 overwritten_frames);
      }
      return {};
    }

    std::uint32_t const idx = *latest;
    DecodedFrame out = pool.slots[idx].decoded;
    auto lease = make_lease(idx);
#if defined(_WIN32)
    if (auto* handle = std::get_if<D3D11FrameHandle>(&out.hardware_handle)) {
      handle->owner = lease;
    }
#elif defined(__linux__)
    if (auto* handle = std::get_if<VaapiFrameHandle>(&out.hardware_handle)) {
      handle->owner = lease;
    }
#endif
    ++taken_frames;
    if (handoff_gate().should_log(taken_frames, 10, 30)) {
      void* texture = nullptr;
      std::uint32_t array_slice = 0;
#if defined(_WIN32)
      if (auto const* handle = std::get_if<D3D11FrameHandle>(&out.hardware_handle)) {
        texture = handle->texture;
        array_slice = handle->array_slice;
      }
#endif
      GG_DEBUG("ffmpeg_handoff: take={} frame={} rtp={} texture={} slice={}",
               taken_frames,
               out.frame_id,
               out.rtp_timestamp,
               texture,
               array_slice);
    }
    return out;
  }

  bool drain_frames() {
    auto& slots = slot_pool->slots;
    while (true) {
      std::uint32_t const slot_index = acquire_frame_slot();
      bool const dropping_for_no_slot = slot_index == kInvalidDecodedFrameSlot;
      AVFrame* target = dropping_for_no_slot ? receive_target_for_drop() : slots[slot_index].frame.get();
      if (target == nullptr) {
        GG_ERROR("av_frame_alloc failed");
        return false;
      }

      int const r = avcodec_receive_frame(codec_ctx.get(), target);
      if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) {
        if (!dropping_for_no_slot) {
          slot_pool->release(slot_index);
        }
        return true;
      }
      if (r < 0) {
        if (!dropping_for_no_slot) {
          slot_pool->release(slot_index);
        }
        // Decode error (corrupt/incomplete AU on a lossy link). Drop and
        // stop draining this round; the pump stays alive and FFmpeg resyncs
        // at the next keyframe. Not fatal - only a true OOM above is.
        log_decode_drop("avcodec_receive_frame", current_au.rtp_timestamp, r);
        return true;
      }

      auto const decoded_time = base::now();
      AVFrame* raw = target;

      if (dropping_for_no_slot) {
        ++overwritten_frames;
        counters.frame_overwrites.increment();
        av_frame_unref(raw);
        continue;
      }

      if (!first_frame_format_logged) {
        GG_INFO("drain_frames: first frame format={} ({}) size={}x{}",
                raw->format,
                av_get_pix_fmt_name(static_cast<AVPixelFormat>(raw->format)),
                raw->width,
                raw->height);
        first_frame_format_logged = true;
      }

      AVPixelFormat const expected_hw_format =
#if defined(_WIN32)
          AV_PIX_FMT_D3D11;
#elif defined(__linux__)
          AV_PIX_FMT_VAAPI;
#else
          AV_PIX_FMT_NONE;
#endif
      if (raw->format != expected_hw_format && !non_hw_format_logged) {
        GG_WARN("drain_frames: received frame with non-hardware format: {} ({})",
                raw->format,
                av_get_pix_fmt_name(static_cast<AVPixelFormat>(raw->format)));
        non_hw_format_logged = true;
      }

      auto& out = slots[slot_index].decoded;
      out = {};
      out.frame_id = next_frame_id++;
      out.width = raw->width;
      out.height = raw->height;
      out.pixel_format = to_video_pixel_format(static_cast<AVPixelFormat>(raw->format));
      out.rtp_timestamp = current_au.rtp_timestamp;
      out.stamps = current_au.stamps;
      out.stamps.decode_end = decoded_time;
#if defined(_WIN32)
      if (raw->format == AV_PIX_FMT_D3D11) {
        void* lock_ctx = nullptr;
        void (*lock_fn)(void*) = nullptr;
        void (*unlock_fn)(void*) = nullptr;
        if (hw_device_ctx && hw_device_ctx->data != nullptr) {
          auto* dev = reinterpret_cast<AVHWDeviceContext*>(hw_device_ctx->data);
          auto* d3d11 = static_cast<AVD3D11VADeviceContext*>(dev->hwctx);
          if (d3d11 != nullptr) {
            lock_ctx = d3d11->lock_ctx;
            lock_fn = d3d11->lock;
            unlock_fn = d3d11->unlock;
          }
        }
        out.hardware_handle = D3D11FrameHandle{
            .texture = raw->data[0],
            .array_slice = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(raw->data[1])),
            .owner = {},
            .d3d11_lock_ctx = lock_ctx,
            .d3d11_lock = lock_fn,
            .d3d11_unlock = unlock_fn,
        };
      }
#elif defined(__linux__)
      if (raw->format == AV_PIX_FMT_VAAPI) {
        auto* dev = reinterpret_cast<AVHWDeviceContext*>(hw_device_ctx->data);
        auto* va = static_cast<AVVAAPIDeviceContext*>(dev->hwctx);
        out.hardware_handle = VaapiFrameHandle{
            .display = va->display,
            .surface_id = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(raw->data[3])),
            .owner = {},
        };
      }
#endif
      out.stamps.decoder_output = base::now();
      publish(slot_index);
      counters.decoded_frames.increment();
    }
  }

  // Attach the pooled Annex-B bytes to the reusable AVPacket without copying
  // the payload. FFmpeg owns the pool lease through the AVBufferRef until its
  // internal packet reference is released.
  [[nodiscard]] bool attach_access_unit_to_packet(AccessUnit& au) noexcept {
    av_packet_unref(packet.get());
    if (!au.bytes || au.bytes.size() == 0) {
      return false;
    }
    if (au.bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
      return false;
    }
    auto* slot = au.bytes.slot();
    auto* data = reinterpret_cast<std::uint8_t*>(au.bytes.data());
    std::memset(au.bytes.padding_begin(), 0, AV_INPUT_BUFFER_PADDING_SIZE);
    AVBufferRef* ref = av_buffer_create(data,
                                        static_cast<int>(au.bytes.size()),
                                        &release_access_unit_buffer,
                                        slot,
                                        AV_BUFFER_FLAG_READONLY);
    if (ref == nullptr) {
      return false;
    }
    packet->buf = ref;
    packet->data = data;
    packet->size = static_cast<int>(au.bytes.size());
    packet->pts = static_cast<std::int64_t>(au.rtp_timestamp);
    packet->dts = packet->pts;
    au.bytes.detach();
    return true;
  }

  // Sends one AU to FFmpeg. Returns false only on an UNRECOVERABLE failure
  // (allocation OOM) so the pump tears down. A decode/data error from a
  // single AU is expected on a lossy radio link: it is logged and dropped,
  // and the pump keeps running so FFmpeg can resync at the next keyframe.
  // (Returning false here for a transient send error was the regression
  // that froze the picture after the first bad AU.)
  bool send_au(AccessUnit& au) {
    if (!au.bytes || au.bytes.size() == 0) {
      return true;
    }
    current_au.stamps.decode_begin = base::now();
    if (!packet) {
      packet.reset(av_packet_alloc());
    }
    if (!packet) {
      GG_ERROR("av_packet_alloc failed");
      return false;
    }
    if (!attach_access_unit_to_packet(au)) {
      GG_ERROR("failed to attach pooled AU buffer to AVPacket");
      return false;
    }

    // EAGAIN means "read output first, then resend this same packet". Any
    // other negative result is a decode/data error: drop this AU and keep
    // going. Only a drain OOM (drain_frames() == false) is fatal.
    for (int attempt = 0; attempt < 2; ++attempt) {
      int const send_r = avcodec_send_packet(codec_ctx.get(), packet.get());
      if (send_r == 0) {
        av_packet_unref(packet.get());
        return drain_frames();
      }
      if (send_r != AVERROR(EAGAIN)) {
        log_decode_drop("avcodec_send_packet", au.rtp_timestamp, send_r);
        av_packet_unref(packet.get());
        return drain_frames();
      }
      // Decoder output buffer is full; drain to free a slot, then retry.
      if (!drain_frames()) {
        return false;
      }
    }
    log_decode_drop("avcodec_send_packet EAGAIN after drain", au.rtp_timestamp, AVERROR(EAGAIN));
    av_packet_unref(packet.get());
    return true;
  }

  void start_pump() {
    {
      std::lock_guard g{queue_mutex};
      queue = std::make_unique<base::BlockingSpscQueue<AccessUnit, 64>>();
    }
    pump_failed.store(false, std::memory_order_release);
    pump_running.store(true, std::memory_order_release);
    pump_thread = std::thread([this] {
      while (auto au = queue->wait_pop()) {
        current_au = std::move(*au);
        current_au.stamps.decoder_dequeue = base::now();
        if (!send_au(current_au)) {
          GG_ERROR("FFmpeg pump stopping after unrecoverable decoder error "
                   "(decoded={}, failures={})",
                   counters.decoded_frames.load(),
                   decode_failures_logged);
          failed.store(true, std::memory_order_release);
          pump_failed.store(true, std::memory_order_release);
          break;
        }
      }
      pump_running.store(false, std::memory_order_release);
    });
  }

  void stop_pump() {
    if (queue) {
      queue->close();
    }
    if (pump_thread.joinable()) {
      pump_thread.join();
    }
    {
      std::lock_guard g{queue_mutex};
      queue.reset();
    }
    pump_running.store(false, std::memory_order_release);
  }
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#else  // GARGOYLE_HAS_FFMPEG

struct FfmpegDecoder::Impl {
  bool unavailable_logged = false;
  std::atomic<bool> failed{true};

  // Cache-line isolated decoder counters sampled by snapshot().
  struct Counters {
    base::CacheIsolatedAtomicU64 configure_failures;
    base::CacheIsolatedAtomicU64 submit_failures;
  };

  Counters counters;
};

#endif  // GARGOYLE_HAS_FFMPEG

FfmpegDecoder::FfmpegDecoder()
    : impl_{std::make_unique<Impl>()} {}

FfmpegDecoder::~FfmpegDecoder() {
  shutdown();
}

FfmpegDecoder::FfmpegDecoder(FfmpegDecoder&&) noexcept = default;
FfmpegDecoder& FfmpegDecoder::operator=(FfmpegDecoder&&) noexcept = default;

#if defined(GARGOYLE_HAS_FFMPEG)

bool FfmpegDecoder::configure(const DecoderConfig& config) {
  auto fail_config = [this]() {
    impl_->failed.store(true, std::memory_order_release);
    impl_->counters.configure_failures.increment();
    return false;
  };

  if (!config.is_complete()) {
    GG_ERROR("decoder config missing required parameter sets");
    return fail_config();
  }

  shutdown();
  impl_->codec = config.codec;
  // Reconfigures should re-fire the diagnostic logs.
  impl_->first_frame_format_logged = false;
  impl_->non_hw_format_logged = false;

  AVCodec const* codec = avcodec_find_decoder(to_av_codec_id(config.codec));
  if (!codec) {
    GG_ERROR("FFmpeg decoder for {} not found", to_string(config.codec));
    return fail_config();
  }

  AVHWDeviceType const hw_type = platform_hw_device_type();
  if (hw_type == AV_HWDEVICE_TYPE_NONE) {
    GG_ERROR("no FFmpeg hardware device for this platform");
    return fail_config();
  }

  impl_->hw_pixel_format = AV_PIX_FMT_NONE;
  for (int i = 0;; ++i) {
    AVCodecHWConfig const* hwc = avcodec_get_hw_config(codec, i);
    if (!hwc)
      break;
    if ((hwc->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) != 0 && hwc->device_type == hw_type) {
      impl_->hw_pixel_format = hwc->pix_fmt;
      break;
    }
  }
  if (impl_->hw_pixel_format == AV_PIX_FMT_NONE) {
    GG_ERROR("decoder does not expose requested hwaccel");
    return fail_config();
  }

  AVBufferRef* raw_device = nullptr;
  int const device_r = av_hwdevice_ctx_create(&raw_device, hw_type, nullptr, nullptr, 0);
  if (device_r < 0) {
    GG_ERROR("av_hwdevice_ctx_create failed: {}", ffmpeg_error(device_r));
    return fail_config();
  }
  impl_->hw_device_ctx.reset(raw_device);

  impl_->codec_ctx.reset(avcodec_alloc_context3(codec));
  if (!impl_->codec_ctx) {
    GG_ERROR("avcodec_alloc_context3 failed");
    return fail_config();
  }
  impl_->codec_ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
  impl_->codec_ctx->flags2 |= AV_CODEC_FLAG2_FAST;
  impl_->codec_ctx->opaque = impl_.get();
  impl_->codec_ctx->get_format = &Impl::select_hw_format;
  impl_->codec_ctx->hw_device_ctx = av_buffer_ref(impl_->hw_device_ctx.get());
  if (!impl_->codec_ctx->hw_device_ctx) {
    GG_ERROR("av_buffer_ref failed");
    return fail_config();
  }

  auto extradata = build_extradata(config);
  if (!extradata.empty()) {
    impl_->codec_ctx->extradata =
        static_cast<std::uint8_t*>(av_mallocz(extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
    if (!impl_->codec_ctx->extradata) {
      GG_ERROR("av_mallocz extradata failed");
      return fail_config();
    }
    std::memcpy(impl_->codec_ctx->extradata, extradata.data(), extradata.size());
    impl_->codec_ctx->extradata_size = static_cast<int>(extradata.size());
  }

  int const open_r = avcodec_open2(impl_->codec_ctx.get(), codec, nullptr);
  if (open_r < 0) {
    GG_ERROR("avcodec_open2 failed: {}", ffmpeg_error(open_r));
    return fail_config();
  }

  impl_->failed.store(false, std::memory_order_release);
  impl_->configured.store(true, std::memory_order_release);
  impl_->start_pump();
  GG_INFO("FFmpeg hardware decoder configured ({})", to_string(config.codec));
  return true;
}

DecoderSubmitResult FfmpegDecoder::submit(AccessUnit&& au) {
  if (!impl_->configured.load(std::memory_order_acquire) || !impl_->codec_ctx) {
    GG_ERROR("decoder.submit called before configure");
    impl_->failed.store(true, std::memory_order_release);
    impl_->counters.submit_failures.increment();
    return DecoderSubmitResult::Failed;
  }
  if (!impl_->pump_running.load(std::memory_order_acquire) || impl_->pump_failed.load(std::memory_order_acquire) ||
      !impl_->queue) {
    GG_ERROR("decoder.submit called after FFmpeg pump stopped");
    impl_->failed.store(true, std::memory_order_release);
    impl_->counters.submit_failures.increment();
    return DecoderSubmitResult::Failed;
  }
  auto const r = impl_->queue->try_push(std::move(au));
  if (r == base::BlockingSpscQueue<AccessUnit, 64>::PushResult::Full) {
    impl_->counters.submit_full.increment();
    return DecoderSubmitResult::Dropped;
  }
  if (r == base::BlockingSpscQueue<AccessUnit, 64>::PushResult::Closed) {
    GG_ERROR("decoder.submit called after queue was closed");
    impl_->failed.store(true, std::memory_order_release);
    impl_->counters.submit_failures.increment();
    return DecoderSubmitResult::Failed;
  }
  impl_->counters.submit_accepted.increment();
  return DecoderSubmitResult::Accepted;
}

std::optional<DecodedFrame> FfmpegDecoder::take_latest_frame() noexcept {
  return impl_->take();
}

decoder::MetricsSnapshot FfmpegDecoder::snapshot() const noexcept {
  decoder::MetricsSnapshot out{};
  out.configure_failures = impl_->counters.configure_failures.load();
  out.submit_accepted = impl_->counters.submit_accepted.load();
  out.submit_full = impl_->counters.submit_full.load();
  out.submit_failures = impl_->counters.submit_failures.load();
  out.decoded_frames = impl_->counters.decoded_frames.load();
  out.decode_failures = impl_->counters.decode_failures.load();
  out.frame_overwrites = impl_->counters.frame_overwrites.load();
  out.configured = impl_->configured.load(std::memory_order_acquire);
  out.failed = impl_->failed.load(std::memory_order_relaxed) || impl_->pump_failed.load(std::memory_order_relaxed);
  return out;
}

void FfmpegDecoder::flush() {
  if (!impl_->configured.load(std::memory_order_acquire) || !impl_->codec_ctx)
    return;
  impl_->stop_pump();
  (void)avcodec_send_packet(impl_->codec_ctx.get(), nullptr);
  (void)impl_->drain_frames();
  impl_->start_pump();
}

void FfmpegDecoder::shutdown() {
  impl_->stop_pump();
  impl_->configured.store(false, std::memory_order_release);
  impl_->failed.store(false, std::memory_order_release);
  // codec_ctx.reset() flushes any outstanding AVBufferRefs FFmpeg holds; their
  // release callbacks return AU buffers to the depayloader's pool, which is
  // still alive (VideoPipeline calls shutdown() before destroying fields).
  impl_->codec_ctx.reset();
  impl_->hw_device_ctx.reset();
  impl_->packet.reset();
  impl_->hw_pixel_format = AV_PIX_FMT_NONE;
  // Release any Ready slots that the renderer never picked up. RenderHeld
  // slots (held by an outstanding lease) are deliberately left alone: their
  // deleters will release through the shared_ptr<SlotPool> the lease captured.
  // Touching their AVFrame here would race with that release.
  while (auto idx = impl_->ready_slots.try_pop()) {
    impl_->slot_pool->release(*idx);
  }
  // drop_frame is pump-thread-only and the pump is joined above, so this is
  // race-free.
  if (impl_->drop_frame) {
    av_frame_unref(impl_->drop_frame.get());
  }
}

#else  // GARGOYLE_HAS_FFMPEG

bool FfmpegDecoder::configure(const DecoderConfig& /*config*/) {
  if (!impl_->unavailable_logged) {
    GG_WARN("FFmpeg decoder unavailable: built without FFmpeg dev libraries");
    impl_->unavailable_logged = true;
  }
  impl_->counters.configure_failures.increment();
  impl_->failed.store(true, std::memory_order_release);
  return false;
}

DecoderSubmitResult FfmpegDecoder::submit(AccessUnit&& /*au*/) {
  impl_->counters.submit_failures.increment();
  impl_->failed.store(true, std::memory_order_release);
  return DecoderSubmitResult::Failed;
}

std::optional<DecodedFrame> FfmpegDecoder::take_latest_frame() noexcept {
  return {};
}

decoder::MetricsSnapshot FfmpegDecoder::snapshot() const noexcept {
  return decoder::MetricsSnapshot{
      .configure_failures = impl_->counters.configure_failures.load(),
      .submit_failures = impl_->counters.submit_failures.load(),
      .failed = impl_->failed.load(std::memory_order_relaxed),
  };
}

void FfmpegDecoder::flush() {}

void FfmpegDecoder::shutdown() {}

#endif  // GARGOYLE_HAS_FFMPEG

}  // namespace gargoyle::video
