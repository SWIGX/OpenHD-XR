#pragma once

// PC hardware decoder. d3d11va on Windows, vaapi on Linux.
//
// Pimpl: <libavcodec/*.h> never appears in this header, so callers and
// the decoder concept check stay free of FFmpeg's transitive includes.
//
// Frame slots live inside Impl. The decoder publishes decoded frames into a
// bounded SPSC ready ring; the renderer drains to the newest available frame
// via take_latest_frame(). Drop-to-newest is intrinsic to FPV - we never want
// to render stale frames.
//
// submit() takes an AccessUnit by rvalue reference: the depayloader
// produces the AU bytes in Annex-B form already, and the decoder pump
// thread takes ownership through an SpscRing without copying.
//
// The compile-time GARGOYLE_HAS_FFMPEG define gates the real
// implementation. When FFmpeg dev libs are absent at build time,
// configure() returns false and submit() returns Failed with a clear log line;
// take_latest_frame() returns nullopt, so the rest of the pipeline still links
// and runs.

#include <memory>
#include <optional>

#include "video/decoder/decoder.h"
#include "video/decoder/snapshot.h"
#include "video/video_types.h"

namespace gargoyle::video {

class FfmpegDecoder {
 public:
  FfmpegDecoder();
  ~FfmpegDecoder();
  FfmpegDecoder(FfmpegDecoder const&) = delete;
  FfmpegDecoder& operator=(FfmpegDecoder const&) = delete;
  FfmpegDecoder(FfmpegDecoder&&) noexcept;
  FfmpegDecoder& operator=(FfmpegDecoder&&) noexcept;

  bool configure(DecoderConfig const& config);
  DecoderSubmitResult submit(AccessUnit&& au);
  std::optional<DecodedFrame> take_latest_frame() noexcept;
  [[nodiscard]] decoder::MetricsSnapshot snapshot() const noexcept;
  void flush();
  void shutdown();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

static_assert(VideoDecoder<FfmpegDecoder>);

}  // namespace gargoyle::video
