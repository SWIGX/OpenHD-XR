# Documentation

This directory holds the developer-facing documentation for OpenHD-XR
(Gargoyle). The project README at the repository root covers build
instructions and external dependencies; what follows is the internal
view: how the code is organized, what conventions it follows, and what
is intentionally incomplete.

## Index

| Document                                                         | Subject                                                                    |
|------------------------------------------------------------------|----------------------------------------------------------------------------|
| [architecture/README.md](architecture/README.md)                 | Top-level architecture overview, module map, config, threading, lifecycle. |
| [architecture/video_pipeline.md](architecture/video_pipeline.md) | UDP ingest, RTP depayload, hardware decode, drop accounting.               |
| [architecture/render.md](architecture/render.md)                 | Renderer concept, XR / flat backends, composition layers, sphere math.     |
| [architecture/hud.md](architecture/hud.md)                       | Canvas, panels, head/world-locked placement, MAVLink panel intent.         |
| [architecture/metrics.md](architecture/metrics.md)               | Scheduler, snapshot model, HDR histograms, lock-free UI buffer.            |
| [architecture/platform_android.md](architecture/platform_android.md) | Android target intent. Not implemented today.                          |
| [design.md](design.md)                                           | Project-wide conventions: error model, hot-path rules, logging.            |

## Glossary

Terms that recur across the architecture documents.

- **Access Unit (AU).** One picture's worth of compressed bytes in
  Annex-B format (4-byte start codes followed by NAL bodies). Produced
  by the codec-specific RTP depayloader, consumed by the decoder.
- **NAL (Network Abstraction Layer) unit.** A single H.264 / H.265
  stream segment. A picture is one or more NALs; the RTP depayloader
  reassembles fragmented NALs (FU-A) and unpacks aggregated NALs
  (STAP-A) before emitting an access unit.
- **Access Unit Pool.** The depayloader-owned ring of preallocated
  fixed-size byte buffers used to assemble access units. The same
  storage travels from the depayloader through FFmpeg back to the pool
  via an `AVBufferRef` free callback, so the access-unit payload is
  never copied. See `src/video/access_unit_buffer.h`.
- **Slot Pool.** The decoder-owned ring of preallocated decoded-frame
  slots. Each slot holds one `AVFrame` plus the `DecodedFrame`
  metadata. Producers (the decoder pump thread) acquire slots,
  consumers (the renderer) hold them via a FrameLease.
- **FrameLease.** A `std::shared_ptr<void>` returned by the decoder's
  slot pool. Its custom deleter releases the slot back into the pool
  when the last reference drops, so the renderer can keep a decoded
  frame alive through the GPU work without bookkeeping.
- **FrameTrace.** A presented-frame latency record (`frame_id`,
  `rtp_timestamp`, `FrameTimestamps`). Published by the renderer
  after a successful present and consumed by the metrics scheduler.
  Drops never produce a FrameTrace; each subsystem that drops work
  owns its own counter.
- **Snapshot.** A POD value object returned by `snapshot()` on a
  subsystem owning observability state. Composed by the metrics
  scheduler into the top-level `metrics::Snapshot`. Snapshots contain
  plain integers, enums, doubles, and nested snapshots only; they
  never hold atomics directly.
- **Sink.** A value-typed callable satisfying `base::NoexceptSink<T,
  Arg>`. Used as the boundary between pipeline stages so the call
  chain inlines and no `std::function` appears on the hot path.
- **Composition layer (OpenXR).** A textured surface submitted to
  `xrEndFrame`. The XR runtime composites layers per-eye with correct
  lens distortion. Gargoyle uses projection layers for the per-eye
  clear plus quad / cylinder / equirect / equirect2 layers for the
  video panel and the HUD.
- **GA (Geometric Algebra).** The 3D Euclidean algebra G3 plus the
  conformal-model dual sphere, used by `src/render/ga_geometry.{h,cc}`
  to construct the spherical patch the video panel maps onto.
