#pragma once

// Plain-data types that flow across the video pipeline boundaries:
// rtp -> depayloader -> decoder -> renderer.
//
// The RTP depayloader emits AccessUnit (one frame's worth of compressed
// bytes in Annex-B format). The decoder consumes AccessUnit and produces
// DecodedFrame. NAL-level concerns are private to the codec-specific
// depayloader (see h264/depayloader.h).
//
// FrameTrace (declared in video/frame_trace.h) is published only after a
// frame reaches presentation. Drops are counted by the subsystem that made
// the drop decision.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <variant>
#include <vector>

#include "video/access_unit_buffer.h"
#include "base/clock.h"
#include "base/sink_concept.h"
#include "video/codec.h"

namespace gargoyle::video {

enum class DecoderSubmitResult : std::uint8_t {
  Accepted,
  Dropped,
  Failed,
};

// Per-stage TimePoints captured as the frame moves through the pipeline.
// Fields are populated in order; unset stages remain default-constructed.
struct FrameTimestamps {
  base::TimePoint first_packet_receive{};
  base::TimePoint last_packet_receive{};
  base::TimePoint access_unit_ready{};
  base::TimePoint decoder_enqueue{};
  base::TimePoint decoder_dequeue{};
  base::TimePoint decode_begin{};
  base::TimePoint decode_end{};
  base::TimePoint decoder_output{};
  base::TimePoint render_begin{};
  // Set on the render thread after the CPU enqueue of the per-frame D3D copy
  // and VideoProcessorBlt commands. "queued", not "done": the GPU work is
  // still in flight; use the *_gpu_ms fields below for actual GPU durations
  // (sampled with a several-frame lag from the timestamp-query ring, so they
  // are valid for histograms/means but not for per-frame correlation).
  base::TimePoint blt_queued{};
  base::TimePoint render_submit{};
  base::TimePoint present_returned{};

  double d3d_copy_gpu_ms = 0.0;
  double d3d_blt_gpu_ms = 0.0;
  double gl_draw_gpu_ms = 0.0;
};

// One frame's worth of compressed bytes in Annex-B format (start codes
// followed by NAL bodies). Owned bytes so the depayloader can release
// the receive thread's stack buffer immediately and the decoder can move
// the buffer through without copying.
struct AccessUnit {
  AccessUnitBuffer bytes;
  std::uint32_t rtp_timestamp = 0;
  FrameTimestamps stamps{};
};

// Compile-time callback contract for depayloaders that emit access units.
template <typename T>
concept AccessUnitSink = base::NoexceptSink<T, AccessUnit>;

// SPS/PPS (H.264) or VPS/SPS/PPS (H.265) bundle, captured by the codec
// depayloader and consumed once by the decoder's configure() call.
struct DecoderConfig {
  Codec codec = Codec::H264;
  std::vector<std::byte> h264_sps;
  std::vector<std::byte> h264_pps;
  std::vector<std::byte> h265_vps;
  std::vector<std::byte> h265_sps;
  std::vector<std::byte> h265_pps;

  [[nodiscard]] bool is_complete() const noexcept {
    if (codec == Codec::H264) {
      return !h264_sps.empty() && !h264_pps.empty();
    }
    return !h265_vps.empty() && !h265_sps.empty() && !h265_pps.empty();
  }
};

// Where the actual pixels live. Renderer-side branches on this when GPU
// interop is wired. For now the decoder emits whatever its hwaccel produced.
enum class VideoPixelFormat {
  Unknown,
  D3D11,
  Vaapi,
  Nv12,
  Rgba,
};

// Opaque lifetime handle for a decoded frame. The decoder constructs this with
// a custom deleter that returns the slot to its pool when the last reference
// is released. Copies share lifetime through shared_ptr's refcount, so the
// renderer can hold the frame across the render path without bookkeeping.
// Type-erased as `void` because the slot/pool types are decoder-internal
// (FFmpeg today, AMediaCodec on Android tomorrow).
using FrameLease = std::shared_ptr<void>;

struct D3D11FrameHandle {
  void* texture = nullptr;
  std::uint32_t array_slice = 0;
  FrameLease owner;
  // FFmpeg D3D11VA lock/unlock callbacks (AVD3D11VADeviceContext::lock /
  // ::unlock). The renderer wraps device-A immediate-context calls
  // (CopySubresourceRegion + Flush) with these so that decoder-thread and
  // render-thread accesses to the FFmpeg-owned device serialize correctly.
  // Null on non-FFmpeg paths; harmless to call through nullptrs after a guard.
  void* d3d11_lock_ctx = nullptr;
  void (*d3d11_lock)(void*) = nullptr;
  void (*d3d11_unlock)(void*) = nullptr;
};

struct VaapiFrameHandle {
  void* display = nullptr;
  std::uint32_t surface_id = 0;
  FrameLease owner;
};

// Boundary type that lets decoders return platform-specific hardware frame
// handles without exposing renderer interop code to decoder implementations.
using HardwareFrameHandle = std::variant<std::monostate, D3D11FrameHandle, VaapiFrameHandle>;

// Represents a single decoded video frame. The `hardware_handle` variant holds
// a hardware-specific texture handle chosen by the decoder. The renderer
// inspects `pixel_format` to determine which handle type to extract.
struct DecodedFrame {
  std::uint64_t frame_id = 0;
  int width = 0;
  int height = 0;
  VideoPixelFormat pixel_format = VideoPixelFormat::Unknown;
  std::uint32_t rtp_timestamp = 0;
  FrameTimestamps stamps{};
  HardwareFrameHandle hardware_handle;
};

}  // namespace gargoyle::video
