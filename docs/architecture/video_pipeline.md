# Video Pipeline

The video pipeline ingests RTP datagrams on a UDP port, reconstructs the
encoded video bitstream, decodes it with hardware acceleration, and hands
the most recent decoded frame to the renderer. The whole chain is composed
at compile time and inlines into a small number of call sites.

This document covers the design of that chain: the templates that wire it
together, the threading model, and the rules that govern how frames travel
from a UDP packet to a GPU texture handle.

## Scope

| In scope                                                                | Out of scope                            |
|-------------------------------------------------------------------------|-----------------------------------------|
| UDP ingest (`net::UdpReceiver`)                                         | MAVLink parsing (today: bound, no-op)   |
| H.264 RTP depayload per RFC 6184                                        | H.265 RTP depayload (stub, not wired)   |
| Hardware decode via FFmpeg (d3d11va on Windows, vaapi on Linux)         | MediaCodec backend for Android          |
| Drop-to-newest frame slot pool                                          | Audio pipeline (separate skeleton)      |
| Per-frame trace timestamps used by [metrics.md](metrics.md)             | Reordering / jitter buffers             |

## Status

- The H.264 path is the only codec wired to a real depayloader. `--video-codec h265`
  is parsed by the CLI but rejected by `Gargoyle::run` at startup
  ([gargoyle.cc](../../src/app/gargoyle.cc)).
- The FFmpeg backend is the only decoder. `decoder_select.h` `#error`s on
  `__ANDROID__`, so non-PC builds do not link.
- Linux's vaapi + DMA-BUF + EGL path is written but has not been compiled
  or run on a real Linux machine.
- A `ParameterSetTracker` as a separately documented stage does not exist;
  SPS/PPS capture is inlined into the H.264 depayloader itself.

## Components

```mermaid
classDiagram
    class VideoPipeline~D,Depay~ {
        +VideoPipeline(Codec)
        +start(port) bool
        +stop() void
        +take_latest_frame() optional~DecodedFrame~
        +snapshot() MetricsSnapshot
        -on_packet(PacketView) void
        -on_access_unit(AccessUnit) void
    }
    class UdpReceiver~H~ {
        +UdpReceiver(H handler)
        +start(port) bool
        +stop() void
        +snapshot() MetricsSnapshot
        -recv_loop() void
    }
    class H264RtpDepayloader~Sink~ {
        +H264RtpDepayloader(Sink)
        +submit_packet(PacketView) void
        +get_config() optional~DecoderConfig~
        +snapshot() MetricsSnapshot
    }
    class VideoDecoder~T~ {
        <<concept>>
        +configure(DecoderConfig) bool
        +submit(AccessUnit) DecoderSubmitResult
        +take_latest_frame() optional~DecodedFrame~
        +snapshot() decoder::MetricsSnapshot
        +flush() void
        +shutdown() void
    }
    class FfmpegDecoder {
        +configure(DecoderConfig) bool
        +submit(AccessUnit) DecoderSubmitResult
        +take_latest_frame() optional~DecodedFrame~
        +snapshot() decoder::MetricsSnapshot
        +flush() void
        +shutdown() void
    }
    class AccessUnitPool {
        +acquire() AccessUnitBuffer
    }
    class AccessUnit {
        +AccessUnitBuffer bytes
        +uint32 rtp_timestamp
        +FrameTimestamps stamps
    }
    class DecodedFrame {
        +uint64 frame_id
        +int width, height
        +VideoPixelFormat pixel_format
        +uint32 rtp_timestamp
        +FrameTimestamps stamps
        +HardwareFrameHandle hardware_handle
    }

    FfmpegDecoder ..|> VideoDecoder
    VideoPipeline *-- UdpReceiver
    VideoPipeline *-- H264RtpDepayloader
    VideoPipeline *-- FfmpegDecoder
    H264RtpDepayloader ..> AccessUnitPool : acquires slots
    H264RtpDepayloader ..> AccessUnit : emits
    FfmpegDecoder ..> AccessUnit : consumes
    FfmpegDecoder ..> DecodedFrame : produces
```

`VideoPipeline` is the only class that holds all three stages. Its template
parameters select the decoder (default `SelectedDecoder` from
`decoder_select.h`) and the depayloader template (default
`h264::H264RtpDepayloader`).

The depayloader is templated on its sink type so the access-unit hand-off
inlines into the UDP RX thread; `VideoPipeline` passes a small struct
(`AccessUnitDispatcher`) that calls back into `on_access_unit`. Likewise,
`UdpReceiver` is templated on its packet handler, and `VideoPipeline`
passes `PacketDispatcher`. There are no `std::function`s, no virtuals,
and no callback registration on the per-packet or per-frame path.

## Receive path

Per-packet flow, all on the video UDP RX thread:

```mermaid
sequenceDiagram
    participant Sock as recvfrom (UDP socket)
    participant Rx as UdpReceiver<PacketDispatcher>
    participant Pipe as VideoPipeline
    participant Depay as H264RtpDepayloader
    participant Pool as AccessUnitPool
    participant Q as BlockingSpscQueue<AU,64><br/>(inside FfmpegDecoder)

    Sock-->>Rx: bytes (up to 64KB stack buffer)
    Note over Rx: capture receive_time = base::now()
    Rx->>Pipe: PacketDispatcher{}(PacketView)
    Pipe->>Depay: submit_packet(PacketView)
    Depay->>Depay: parse RTP header, track sequence
    alt SPS or PPS NAL
        Depay->>Depay: store into DecoderConfig
    end
    alt FU-A start
        Depay->>Pool: acquire() (if no AU in progress)
        Pool-->>Depay: AccessUnitBuffer
        Depay->>Depay: append 4-byte Annex-B start code +<br/>reconstructed NAL header
    else FU-A middle/end
        Depay->>Depay: append fragment to current AU
    else STAP-A
        Depay->>Depay: split into sub-NALs, append each
    else single NAL
        Depay->>Depay: append start code + bytes
    end
    alt marker bit OR new RTP timestamp
        Depay->>Pipe: AccessUnitDispatcher{}(AccessUnit)
        Pipe->>Pipe: on_access_unit(au)
        alt decoder not yet configured
            Pipe->>Depay: get_config()
            Depay-->>Pipe: DecoderConfig (SPS+PPS captured)
            Pipe->>Q: configure(...)
        end
        Note over Pipe: stamp decoder_enqueue = base::now()
        Pipe->>Q: try_push(AccessUnit)
    end
```

Key properties of this path:

- `UdpReceiver::recv_loop` blocks on `recvfrom` with a 100ms timeout and a
  4 MiB `SO_RCVBUF`. The receive thread captures `base::now()` once per
  packet and hands a `PacketView` (`span` + timestamp) to the handler.
- The H.264 depayloader pulls reusable storage from an `AccessUnitPool`
  (96 slots, 512 KiB each, see
  [access_unit_buffer.h](../../src/video/access_unit_buffer.h)). The
  slot is released through `AccessUnitBuffer::release_slot`, which is
  installed as the FFmpeg `AVBufferRef` free callback. The same
  underlying storage thus travels from the depayloader through FFmpeg
  back to the pool without copies.
- A sequence-number gap drops any in-progress fragment and resyncs on the
  next clean access-unit boundary. The pipeline does not jitter-buffer
  packets; OpenHD provides ordered delivery via FEC, and a missing IDR
  resyncs the decoder on the next keyframe.
- The decoder is lazily configured: SPS+PPS are repeated in-band by
  OpenHD's encoder, so the first call to `decoder.configure()` happens
  the first time `DecoderConfig::is_complete()` is true.

## Access unit storage

`AccessUnitBuffer` is a movable handle to a pool-owned byte slot:

- Capacity is fixed (`kAccessUnitBufferBytes = 512 KiB` plus 64 bytes of
  trailing padding for FFmpeg's `AV_INPUT_BUFFER_PADDING_SIZE`).
- The pool is a fixed array of `Slot`s with `std::atomic<bool> free`
  flags; `acquire()` does a wait-free scan starting from a hint index.
- The `Slot*` is opaque to consumers: it travels through FFmpeg as the
  `AVBufferRef` opaque pointer. Release is `O(1)` and thread-safe (just
  sets `slot->free = true`), which lets the FFmpeg internal pool drop
  the buffer from any thread without coordinating with the pool owner.
- The lifetime contract is documented in
  [access_unit_buffer.h](../../src/video/access_unit_buffer.h): the pool
  must outlive any held lease, which is achieved by tearing down the
  decoder (which drains FFmpeg's refs) before destroying the
  depayloader.

The pool is sized for the worst-case in flight set: one in-depayloader
assembly + 64 queued AUs (decoder queue capacity) + a few briefly held by
FFmpeg.

## Decode path

The decoder runs on its own pump thread to keep the UDP RX thread free.
`FfmpegDecoder::submit` is a wait-free producer-side push into a 64-slot
`BlockingSpscQueue`; the pump thread blocks on `wait_pop` and runs the
FFmpeg send/receive pair.

```mermaid
sequenceDiagram
    participant Depay as VideoPipeline.on_access_unit
    participant Q as BlockingSpscQueue<AU,64>
    participant Pump as Decoder pump thread
    participant FF as FFmpeg<br/>(avcodec_send_packet /<br/>avcodec_receive_frame)
    participant Slots as Slot pool (8)
    participant Ready as SpscRing<uint32_t,8>
    participant Render as Render thread<br/>(take_latest_frame)

    Depay->>Q: try_push(AccessUnit)
    Note over Pump: wait_pop() returns AccessUnit
    Pump->>Slots: acquire_frame_slot()
    alt all 8 slots in use downstream
        Pump->>FF: avcodec_receive_frame into drop_frame
        Note over Pump: frame_overwrites++
    else slot available
        Pump->>FF: send_packet + receive_frame into slot
        Note over Pump: stamp decode_begin / decode_end /<br/>decoder_output
        Pump->>Ready: try_push(slot_index)
    end

    Note over Render: per render frame
    Render->>Ready: try_pop loop
    loop drain to newest
        Ready-->>Render: slot_index
        Note over Render: release any skipped slot back to pool
    end
    Render->>Slots: read DecodedFrame from latest slot
    Render->>Render: hold via FrameLease (shared_ptr)
    Note over Render: lease deleter releases slot when last copy drops
```

The pump thread alone runs FFmpeg's per-frame work. The render thread
only ever reads the latest published slot index and constructs a
`FrameLease` (a `std::shared_ptr<void>`) whose custom deleter releases
the slot back into the pool when the last reference drops.

### Drop to newest

The ready ring is FIFO (8 slots, 7 usable), but the render thread
reconstructs latest-wins semantics on the consumer side: it drains the
ring all the way to the newest available index, releasing every skipped
slot immediately. The release path is the same `pool.release` that
runs from the lease deleter, so an "abandoned" slot is just immediately
free again.

This is the only point where the policy "newest frame wins" is enforced;
the FFmpeg pump itself produces frames in submit order. The asymmetry is
intentional: dropping at the consumer rather than at the producer means
the decoder pipeline state (reference frames, in-flight surfaces) is
never broken by a renderer that runs late.

### Slot pool lifetime

```mermaid
stateDiagram-v2
    [*] --> Free : slot allocated by pool ctor
    Free --> Writing : pump acquires (CAS in_use=true)
    Writing --> Ready : pump publishes slot_index to SpscRing
    Ready --> Held : render drains, picks newest
    Ready --> Free : render skipped this slot to reach a newer one
    Held --> Free : last FrameLease shared_ptr ref drops -> pool.release
```

A slot in the `Held` state contributes back-pressure to the decoder pump
through `acquire_frame_slot()`. If the renderer holds all 8 slots
(unusual but possible during a stall), the pump receives into a
throwaway `drop_frame` and counts the access unit as `frame_overwrites`.
The FFmpeg state stays valid.

## Configuration and lazy startup

The pipeline does not require pre-configuration of `width`/`height`/
profile. The depayloader watches for SPS (NAL type 7) and PPS (NAL type 8) NALs and captures them into a `DecoderConfig`. On the first access
unit that arrives after `DecoderConfig::is_complete()` becomes true,
`VideoPipeline::on_access_unit` calls `decoder.configure()` and starts
forwarding access units to the queue.

A typical OpenHD encoder repeats SPS/PPS in-band frequently enough that
no special action is needed on stream resume or codec hot-restart; the
captured `DecoderConfig` is treated as authoritative once complete.

## Hardware frame hand-off

`DecodedFrame::hardware_handle` is a `std::variant` of the per-platform
GPU handle types:

```mermaid
classDiagram
    class HardwareFrameHandle {
        <<variant>>
    }
    class D3D11FrameHandle {
        +ID3D11Texture2D* texture
        +uint32 array_slice
        +FrameLease owner
        +d3d11_lock / d3d11_unlock<br/>(FFmpeg AVD3D11VADeviceContext)
    }
    class VaapiFrameHandle {
        +VADisplay display
        +VASurfaceID surface_id
        +FrameLease owner
    }
    HardwareFrameHandle <|.. D3D11FrameHandle
    HardwareFrameHandle <|.. VaapiFrameHandle
```

The decoder constructs the appropriate handle when it dequeues a frame
from FFmpeg. The render side (`SelectedVideoTexture` in
[render.md](render.md)) branches on `DecodedFrame::pixel_format` and
extracts the matching variant alternative. The handle carries its own
`FrameLease` so the GPU texture remains valid for the duration of the
draw.

### Decoder unavailability

If FFmpeg is not present at build time (`GARGOYLE_HAS_FFMPEG` undefined),
`FfmpegDecoder::Impl` falls back to a stub branch: `configure()` returns
false, `submit()` returns `Failed`, `take_latest_frame()` returns
`nullopt`. The rest of the pipeline still links and runs; the renderer
shows the "waiting for stream" placeholder indefinitely. This makes
non-Windows or no-FFmpeg builds useful for iterating on rendering and
HUD code.

## Drop accounting

Every place in the pipeline that decides to drop work owns the
corresponding counter. There is no shared drop tally and no exception
propagation; the consumer of metrics reads each counter directly. The
table below lists each drop point, the owning counter, and the
condition that triggers it.

| Stage           | Location                                                      | Counter                                  | Trigger                                                                                |
|-----------------|---------------------------------------------------------------|------------------------------------------|----------------------------------------------------------------------------------------|
| UDP recv        | `UdpReceiver::recv_loop`                                      | `errors` (and state -> `Error`)          | `recvfrom` returned an error.                                                          |
| RTP header      | `H264RtpDepayloader::submit_packet`                           | `malformed_rtp_packets`                  | Header parse failed.                                                                   |
| Sequence gap    | `H264RtpDepayloader::submit_packet`                           | `rtp_sequence_gaps` (+ in-progress AU)   | RTP sequence number jumped; any FU-A in progress is invalidated.                       |
| NAL handling    | `H264RtpDepayloader::handle_*` malformed branches             | `malformed_payloads` + `depayload_drops` | Truncated STAP-A, empty NAL, bad FU header.                                            |
| NAL handling    | `H264RtpDepayloader::handle_h264` unknown branch              | `unsupported_payloads` + `depayload_drops` | NAL type is outside the recognized set.                                              |
| FU-A reassembly | `H264RtpDepayloader::handle_fu_a` mid-stream / post-gap       | `dropped_fragments` + `depayload_drops`  | FU-A continuation arrives without a start, or starts after a sequence gap.             |
| AU acquire      | `H264RtpDepayloader::begin_au`                                | `access_units_dropped_pool_exhausted` + `depayload_drops` | `AccessUnitPool::acquire()` could not find a free slot.                |
| AU append       | `H264RtpDepayloader::process_nal` / `handle_fu_a` overflow    | `access_units_dropped_overflow` + `depayload_drops` | Append exceeded the 512 KiB per-slot capacity.                              |
| AU flush        | `H264RtpDepayloader::flush_au` before SPS+PPS captured        | `access_units_dropped_before_config`     | Access unit assembled before `DecoderConfig::is_complete()` was true.                  |
| Decoder submit  | `FfmpegDecoder::submit` returning `Dropped`                   | `submit_full`                            | `BlockingSpscQueue` was full.                                                          |
| Decoder submit  | `FfmpegDecoder::submit` returning `Failed`                    | `submit_failures` (latched)              | Decoder is in a failed state.                                                          |
| Decoder pump    | `FfmpegDecoder::Impl` pump thread                             | `decode_failures`                        | `avcodec_send_packet` / `avcodec_receive_frame` returned a hard error.                 |
| Decoder publish | Pump thread, no slot available                                | `frame_overwrites`                       | All 8 slots are held by the renderer; pump receives into `drop_frame` and discards it. |
| Renderer submit | `XrRenderer::submit_video_frame` / `FlatRenderer::submit_video_frame` | `texture_update_failures`        | GPU interop import or per-frame blit failed.                                           |
| Frame trace     | Renderer publishing to `metrics::SampleChannel`               | `dropped_samples` (channel-owned)        | `FrameTrace` channel ring was full.                                                    |

Two drop points additionally enforce the **drop-to-newest** invariant
that defines the pipeline. They are not error conditions; they are how
the system guarantees the renderer sees the most recent decoded frame:

- The decoder pump increments `frame_overwrites` when it must skip a
  fresh decode result because the previous one is still held by the
  renderer. The newer frame is discarded; the renderer keeps the one
  it has and will move forward on the next take.
- The renderer's `take_latest_frame` drains the ready ring all the way
  to the newest slot. Any slot it skipped past on the way is released
  back into the pool immediately. These slot releases are not counted
  as drops; the slot's previous content was never going to be
  displayed.

The two combine to keep the pipeline state-stable under pressure: the
decoder never blocks waiting for the renderer to catch up, and the
renderer never displays a frame older than the newest one currently
available.

## Trace timestamps

Every stage stamps a `base::TimePoint` on the access unit / decoded
frame as it passes through. The full set lives in
`video::FrameTimestamps`:

| Stamp                     | Set by                                | When                                                |
|---------------------------|---------------------------------------|-----------------------------------------------------|
| `first_packet_receive`    | H.264 depayloader                     | First packet of the access unit                     |
| `last_packet_receive`     | H.264 depayloader                     | Each packet                                         |
| `access_unit_ready`       | H.264 depayloader                     | Just before emitting `AccessUnit` to the sink       |
| `decoder_enqueue`         | `VideoPipeline::on_access_unit`       | Before `decoder.submit()`                           |
| `decoder_dequeue`         | Pump thread                           | After `wait_pop()` returns                          |
| `decode_begin`            | Pump thread                           | Before `avcodec_send_packet`                        |
| `decode_end`              | Pump thread                           | After `avcodec_receive_frame`                       |
| `decoder_output`          | Pump thread                           | After the slot is filled, before `ready` push       |
| `render_begin`            | Renderer                              | At the start of `submit_video_frame`                |
| `blt_queued`              | Video texture (interop)               | After the per-frame copy / blit is enqueued         |
| `render_submit`           | Renderer                              | After all per-frame CPU work for the compositor     |
| `present_returned`        | Renderer                              | After `xrEndFrame` / `SDL_GL_SwapWindow` returns    |
| `d3d_copy_gpu_ms`         | D3D11 GPU timer                       | Sampled from a query ring (multi-frame lag)         |
| `d3d_blt_gpu_ms`          | D3D11 GPU timer                       | Sampled from a query ring                           |
| `gl_draw_gpu_ms`          | GL GPU timer                          | Sampled from a query ring                           |

The renderer publishes the populated `FrameTrace` into a
`metrics::SampleChannel` only after `present_returned` is set. See
[metrics.md](metrics.md) for the aggregation side.

## Adding a new depayloader

The depayloader is the codec-specific concern. H.265 requires:

1. Implement `h265::H265RtpDepayloader<AccessUnitSink S>` in
   [video/h265/depayloader.h](../../src/video/h265/depayloader.h). The
   stub already declares the class. Mirror the H.264 shape:
   - Track RTP sequence numbers, resync on gap.
   - Handle Aggregation Packets (payload type 48) and Fragmentation
     Units (payload type 49) per RFC 7798.
   - The H.265 NAL header is two bytes; `nal_unit_type` is bits 1-6 of
     byte 0: `(byte_value(b) >> 1) & 0x3f`.
   - Capture VPS (32), SPS (33), and PPS (34) into `DecoderConfig`. Set
     `cfg.codec = Codec::H265` and write into `h265_vps`/`h265_sps`/
     `h265_pps`.
2. Lift the H.265 gate in `Gargoyle::run` so the runtime can construct a
   pipeline with an H.265 depayloader template parameter:
   ```cpp
   if (config.video_codec == Codec::H265) {
       video::VideoPipeline<SelectedDecoder, h265::H265RtpDepayloader> pipe{...};
       // ...
   } else {
       video::VideoPipeline<> pipe{...};
       // ...
   }
   ```
3. FFmpeg already handles HEVC (`AV_CODEC_ID_HEVC` in
   [ffmpeg_decoder.cc](../../src/video/decoder/ffmpeg_decoder.cc)); the
   `build_extradata` helper already concatenates VPS + SPS + PPS into
   the codec extradata format for H.265.

The same shape would extend to any other codec / packetization: write a
depayloader that emits `AccessUnit` (Annex-B-formatted bytes), wire it
in as the `VideoPipeline` second template parameter, and `FfmpegDecoder`
consumes it transparently as long as `Codec` resolves to a known
`AVCodecID`.

## Adding a new decoder

`VideoDecoder` is a concept satisfied by `FfmpegDecoder`. Adding a new
backend means:

1. Write a class with the methods in the concept (see
   [video/decoder/decoder.h](../../src/video/decoder/decoder.h)). The
   constraint is checked via `static_assert(VideoDecoder<T>)` at the
   bottom of the new header.
2. Add a compile-time selector in
   [decoder_select.h](../../src/video/decoder/decoder_select.h), e.g.:
   ```cpp
   #if defined(__ANDROID__)
   #include "video/decoder/mediacodec_decoder.h"
   namespace gargoyle::video { using SelectedDecoder = MediaCodecDecoder; }
   #endif
   ```
3. Provide a matching `SelectedVideoTexture` for the platform's hardware
   frame handle (see [render.md](render.md) and
   [platform_android.md](platform_android.md)).

No call site in `VideoPipeline`, the renderer, or `app/gargoyle.cc`
changes. `using SelectedDecoder = X` propagates through `VideoPipeline`'s
default template argument.

## Cross-references

- Render thread side of the hand-off: [render.md](render.md), section
  "Video texture and submit path".
- Latency aggregation: [metrics.md](metrics.md), section
  "Frame latency aggregator".
- Decoder backend for Android: [platform_android.md](platform_android.md).
