# OpenHD-XR Architecture

This directory documents the high-level architecture of OpenHD-XR (codename
Gargoyle). It is intended as an entry point for engineers joining the
project. Each subsystem has its own document with diagrams and a class-level
overview.

For terminology and the broader documentation index, see
[../README.md](../README.md). For project-wide conventions (error
model, hot-path rules, logging), see [../design.md](../design.md).

| Document                                          | Subject                                                                       |
|---------------------------------------------------|-------------------------------------------------------------------------------|
| [README.md](README.md)                            | This file. Project overview, module map, configuration, threading, lifecycle. |
| [video_pipeline.md](video_pipeline.md)            | UDP ingest, RTP depayload, hardware-accelerated decode, frame handoff.        |
| [render.md](render.md)                            | Renderer concept, XR / flat backends, composition layers, sphere geometry.    |
| [hud.md](hud.md)                                  | Canvas, panels, head/world-locked placement, MAVLink panel intent.            |
| [metrics.md](metrics.md)                          | Scheduler, snapshot model, HDR histograms, lock-free UI buffer.               |
| [platform_android.md](platform_android.md)        | Android target intent. Not implemented today.                                 |

## What this project is

OpenHD-XR is a VR-native ground station front-end for OpenHD. It binds to the
RTP video stream and MAVLink telemetry that an OpenHD ground unit emits on
the local network, decodes the video locally, and presents the result in VR
via OpenXR composition layers, alongside a HUD. A windowed (non-XR)
"flatmode" renderer is also supported as a development aid.

The runtime layer is C++23, single binary, with platform-conditional source
files. The decoder, GL interop texture, and renderer are selected at compile
time; one concrete implementation per build.

## Status and known limitations

This is a single-person project developed under tight time constraints, which
shaped the trade-offs visible in the codebase: rapid iteration was favored
over thorough testing and exhaustive design validation. Notable gaps:

- **Linux**: the CMake presets and the Linux-specific paths (vaapi +
  DMA-BUF + EGL interop) exist, but the Linux build has not been compiled
  or run. The Windows build is the only path that has actually been
  exercised end-to-end.
- **Android**: not implemented. The decoder and video-texture selection
  headers explicitly `#error` on `__ANDROID__`. The design slot exists; the
  code does not. See [platform_android.md](platform_android.md).
- **MAVLink**: a UDP receiver is bound to the configured MAVLink port and
  counts packets, but no parser, no `VehicleState`, and no telemetry HUD
  panel exist yet. The receiver uses a no-op packet handler.
- **Audio**: header-only skeleton (`src/audio/`). No sockets, no decoder, no
  output. See "Audio pipeline" below.
- **H.265**: the CLI accepts `--video-codec h265` but `Gargoyle::run`
  rejects it at startup. Only the H.264 depayloader is wired.
- **Geometric algebra sphere mapping**: the equirect / equirect2 path that
  maps the source video onto a finite sphere patch is implemented and
  selected at runtime, but the projection does not currently look correct
  on the sphere (it behaves closer to a cylindrical map than a proper
  spherical patch). See the "Geometric algebra" section of
  [render.md](render.md).
- **Configurability**: many runtime knobs exist in `AppConfig` but only a
  subset is exposed through the TOML config file or CLI. The rest are
  reachable only by editing the defaults.

## Top-level module layout

```mermaid
flowchart LR
    main["main.cc"] --> app
    subgraph app["src/app"]
        cli["cli"]
        config["config"]
        gargoyle["Gargoyle"]
        render_loop["run_render_loop"]
    end
    subgraph base["src/base"]
        primitives["log, clock, check,<br/>SpscRing, BlockingSpscQueue,<br/>CacheIsolatedAtomic,<br/>NoexceptSink, AccessUnitBuffer pool"]
    end
    subgraph net["src/net"]
        udp["UdpReceiver<H>"]
        rtp["rtp_header"]
        socket["udp_socket"]
    end
    subgraph video["src/video"]
        pipeline["VideoPipeline<D,Depay>"]
        h264["h264::Depayloader"]
        h265["h265::Depayloader<br/>(stub)"]
        decoder["FfmpegDecoder"]
    end
    subgraph render["src/render"]
        renderer_concept["Renderer concept"]
        xr["XrRenderer"]
        flat["FlatRenderer"]
        interop["VideoTexture interop"]
        ga["ga_geometry"]
    end
    subgraph hud["src/hud"]
        hud_renderer["HudRenderer"]
        canvas["Canvas"]
        panels["MetricsPanel, ..."]
    end
    subgraph metrics["src/metrics"]
        scheduler["Scheduler thread"]
        engine["MetricsEngine"]
        ui_buf["UIMetricsBuffer<br/>(triple-buffered)"]
    end
    subgraph audio["src/audio (stub)"]
        audio_pipeline["AudioPipeline"]
    end

    gargoyle --> video
    gargoyle --> net
    gargoyle --> render
    gargoyle --> metrics
    render_loop --> render
    render_loop --> hud
    render --> hud
    render --> interop
    render --> ga
    video --> net
    metrics --> hud
    metrics --> video
    metrics --> net
    metrics --> render
    app --> base
    net --> base
    video --> base
    render --> base
    hud --> base
    metrics --> base
    audio --> base
```

### `src/base`

Project-wide primitives. Nothing in this directory knows about video,
rendering, or any subsystem. Everything above depends on it.

Notable contents:

- **`log.{h,cc}`** wraps spdlog and exposes `GG_INFO` / `GG_DEBUG` /
  `GG_WARN` / `GG_ERROR` macros that route through a per-file
  `GG_LOG_CONTEXT` subsystem tag.
- **`check.h`** provides `GG_CHECK` / `GG_DCHECK` / `GG_FATAL` for
  invariant enforcement; failures log through the same spdlog stream and
  abort.
- **`clock.h`** declares `base::Clock = std::chrono::steady_clock` and
  `base::TimePoint`. Every timestamp in the pipeline uses these.
- **`sink_concept.h`** defines the `base::NoexceptSink<T, Arg>` concept used
  to express the noexcept value-consuming callback contract that recurs
  across the pipeline (packet handlers, NAL sinks, access-unit sinks,
  frame-trace sinks). See "Pipeline composition" below.
- **`spsc_ring.h`** is a wait-free single-producer / single-consumer ring
  with cache-line isolated indices and producer/consumer index caches to
  avoid cross-core invalidation traffic on the fast path.
- **`blocking_spsc_queue.h`** layers an eventcount-style sleep/notify on
  top of `SpscRing` for the decoder pump thread, which needs to block when
  the queue is empty.
- **`cache_isolated_atomic.h`** provides counters and state atomics aligned
  to a full cache line so producer writes do not false-share with reader
  loads on a different core.
- **`try.h`** offers `GG_TRY` / `GG_TRY_ASSIGN` macros for short-circuiting
  on `std::expected` chains.
- **`diag.h`** gates verbose diagnostic logging behind environment
  variables (`GARGOYLE_FRAME_HANDOFF_DIAG`, `GARGOYLE_FLAT_RENDER_DIAG`,
  ...) so the hot path stays quiet by default.

### `src/app`

The orchestration layer. Owns the `Gargoyle` application object, the CLI
and TOML config parsers, and the render loop driver. It is the only
directory that wires the other subsystems together.

- **`cli.{h,cc}`** parses `--flatmode`, `--quit-after`, `--video-codec`,
  `--force-config`, and `--help`. Returns `std::expected<ParsedCli, int>`
  where the error is the exit code (`2` on usage error, `0` on `--help`).
- **`config.{h,cc}`** loads `gargoyle.toml` from the binary's directory,
  filling an `AppConfig` struct; CLI flags then override TOML values.
  `--force-config` rewrites the TOML file with the compiled-in defaults.
  See "Configuration" below.
- **`gargoyle.{h,cc}`** is the application class. It owns the
  `VideoPipeline`, the MAVLink `UdpReceiver`, and dispatches to either
  `XrRenderer` or `FlatRenderer` depending on `config.flatmode`.
- **`render_loop.h`** is the templated per-frame loop driver. It is
  parameterized on a `render::Renderer` concept and a frame source, and
  contains no graphics or domain logic itself.

## Lifecycle

```mermaid
sequenceDiagram
    participant main
    participant CLI as parse_cli
    participant Cfg as load_config
    participant App as Gargoyle
    participant Vid as VideoPipeline
    participant Mav as UdpReceiver<NoopHandler>
    participant Sch as metrics::Scheduler
    participant R as Renderer<br/>(Xr or Flat)

    main->>CLI: argc, argv
    CLI-->>main: ParsedCli
    main->>Cfg: ParsedCli
    Cfg-->>main: AppConfig
    main->>App: Gargoyle{config}
    App->>Vid: start(video_port)
    App->>Mav: start(mavlink_port)
    App->>R: construct(frame_traces_pub, hud_config)
    App->>R: initialize()
    App->>Sch: start()
    loop per frame
        App->>R: wait_frame()
        App->>Vid: take_latest_frame()
        Vid-->>App: optional<DecodedFrame>
        App->>R: submit_video_frame(frame)
        App->>R: update_hud(state)
        App->>R: present_frame()
    end
    App->>Sch: stop()
    App->>R: shutdown()
    App->>Mav: stop()
    App->>Vid: stop()
```

## Pipeline composition

OpenHD-XR avoids virtual dispatch and `std::function` on every hot path
that runs per packet or per frame. Boundaries between stages are expressed
as C++20 concepts, and concrete types satisfy them at compile time. Stages
that produce values for the next stage hold their downstream as a
value-typed sink (a small callable). Calls through the stack inline.

The recurring sink concept lives in [base/sink_concept.h](../../src/base/sink_concept.h):

```cpp
template <class T, class Arg>
concept NoexceptSink = std::is_nothrow_invocable_r_v<void, T&, Arg>;
```

Each layer wraps it in a named alias:

| Concept             | Header                       | Carries              |
|---------------------|------------------------------|----------------------|
| `net::PacketHandler`| `net/packet_handler.h`       | `net::PacketView`    |
| `video::AccessUnitSink` | `video/video_types.h`    | `video::AccessUnit`  |
| `render::Renderer`  | `render/renderer.h`          | (Renderer protocol)  |
| `render::VideoTexture` | `render/interop/video_texture.h` | GPU interop wrapper |
| `video::VideoDecoder` | `video/decoder/decoder.h`  | Decoder protocol     |
| `hud::HudPanel`     | `hud/hud_panel.h`            | Canvas + region + state |

The video pipeline composes these into one inlined chain:

```mermaid
flowchart LR
    udp["UdpReceiver&lt;PacketHandler&gt;"]
    depay["h264::H264RtpDepayloader&lt;AccessUnitSink&gt;"]
    dec["FfmpegDecoder"]
    udp -- "PacketView" --> depay
    depay -- "AccessUnit" --> dec
    dec -- "DecodedFrame slot" --> renderer["render thread<br/>take_latest_frame()"]
```

The depayloader template parameter is the *next* stage; the decoder is
held by the `VideoPipeline` directly and acts as the access-unit sink.
Codec-specific depayloaders (H.264 today, H.265 stubbed) are added by
passing a different depayloader template to `VideoPipeline`'s second
template parameter. See [video_pipeline.md](video_pipeline.md).

## Threading model

OpenHD-XR runs four kinds of threads when fully configured:

```mermaid
flowchart TB
    subgraph Main["Main thread"]
        main_loop["app::run_render_loop<br/>+ Renderer::wait_frame /<br/>submit_video_frame / present_frame"]
    end
    subgraph UdpV["Video UDP RX thread"]
        recv_v["UdpReceiver::recv_loop<br/>-> H264 depayload<br/>-> decoder.submit() (try_push)"]
    end
    subgraph UdpM["MAVLink UDP RX thread"]
        recv_m["UdpReceiver::recv_loop<br/>-> NoopPacketHandler"]
    end
    subgraph Dec["Decoder pump thread"]
        pump["BlockingSpscQueue::wait_pop()<br/>-> FFmpeg send_packet /<br/>receive_frame -> publish slot"]
    end
    subgraph Sch["Metrics scheduler thread"]
        tick["Scheduler::tick<br/>drain trace samples,<br/>aggregate, format,<br/>publish UIMetricsBuffer"]
    end

    recv_v -- "AccessUnit (SPSC)" --> pump
    pump -- "slot index (SPSC)" --> main_loop
    main_loop -- "FrameTrace (SPSC)" --> Sch
    Sch -- "UIMetricsBuffer (triple-buffer)" --> main_loop
```

Thread boundaries are crossed exclusively through wait-free or near-wait-free
SPSC queues from `src/base/`:

- The depayloader writes into the decoder's `BlockingSpscQueue<AccessUnit,
  64>`. The pump thread blocks on it via a futex-backed eventcount.
- The decoder pump publishes decoded frame slot indices through a
  `SpscRing<uint32_t, 8>` ring. The render thread drains it on every
  frame.
- The render thread publishes `video::FrameTrace` records into
  `metrics::SampleChannel<FrameTrace, 512>` (also a `SpscRing` wrapper).
  The scheduler thread drains the channel and aggregates.
- The scheduler thread publishes formatted `metrics::UIMetricsBuffer`
  values into a triple-buffered slot inside `hud::MetricsPanelModel`. The
  render thread acquires the latest valid buffer.

### Always take the latest

A fundamental property: at every queue boundary, the consumer reads the
*newest* available value and lets older ones drop. This applies to:

- The decoder slot pool. The renderer drains the ready ring all the way
  to the newest slot; older slots are released back to the pool and
  counted as overwrites.
- `MetricsPanelModel::acquire_latest()` returns a pointer to the latest
  published buffer; older buffers become scratch space for the next
  publisher write.
- `UdpReceiver` itself does not buffer; the depayloader handles each
  datagram inline before the next `recvfrom` call returns.

FPV (first-person view) cannot tolerate stale frames. A one-second-old
frame is wrong; dropping it is correct.

### Render thread isolation

The render loop is currently driven from the main thread for simplicity,
but it does no domain work, holds no shared mutable state, and never blocks
on anything other than `xrWaitFrame` / SDL events. Moving the loop onto its
own thread is intended to be a localized change:

- `app/gargoyle.cc` spawns a `std::jthread` that calls `run_render_loop`
  instead of calling it directly.
- The MAVLink UDP receiver and the metrics scheduler already run on
  background threads, so the main thread becomes a coordinator only.

The render thread already owns the GL context exclusively and consumes
frames through `pipeline.take_latest_frame()`. No code outside the
renderer touches GL state. The hand-off into the renderer is structured
to make this move possible without rewiring subsystems.

## Configuration

The config file is `gargoyle.toml`, located next to the executable
(`get_executable_directory()` in [config.cc](../../src/app/config.cc)).

### How the config is built

`main` runs three stages in order:

1. **CLI parse.** `app::parse_cli` produces a `ParsedCli`. CLI errors
   return early with the appropriate exit code.
2. **Config load.** `app::load_config(cli)` resolves the TOML file path
   relative to the executable. If the file does not exist, or
   `--force-config` was passed, `write_default_config` is called first;
   it serializes the compiled-in defaults from `app::defaults`
   (`kVideoLayout`, `kMetricsLayout`) plus the hardcoded transport
   defaults (`port 5600`, `codec "h264"`, `port 14550`, the two
   latency-window milliseconds). The defaults live in
   [config.h](../../src/app/config.h).
3. **CLI override.** A small list of `ParsedCli` fields override the
   loaded TOML values: `flatmode`, `quit_after_sec`, and (when set
   via `--video-codec`) the codec.

`AppConfig` is then handed to the `Gargoyle` constructor and consumed
by the renderer and the metrics scheduler.

```mermaid
classDiagram
    class AppConfig {
        +bool flatmode
        +int quit_after_sec
        +video::Codec video_codec
        +uint16_t video_port
        +uint16_t mavlink_port
        +ms metrics_log_latency_window
        +ms metrics_panel_latency_window
        +hud::PanelConfig metrics_layout
        +hud::PanelConfig video_layout
    }
    class PanelConfig {
        +bool visible
        +HudPlacement placement
        +float scale
        +float depth
        +float x_offset, y_offset
        +float pitch, yaw, roll
        +float radius
        +float source_horizontal_fov_deg
        +float source_vertical_fov_deg
        +PanelLayerType layer_type
        +float[4] padded_sphere_color
    }
    AppConfig "1" *-- "2" PanelConfig : metrics + video
```

### What the TOML file looks like today

The TOML file written by the default-config path has the following
section layout:

| Section          | Keys                                                                                                                          | What it controls                                                                  |
|------------------|-------------------------------------------------------------------------------------------------------------------------------|-----------------------------------------------------------------------------------|
| `[app]`          | `flatmode`                                                                                                                    | Renderer choice (`XrRenderer` vs `FlatRenderer`).                                 |
| `[video]`        | `port`, `codec`                                                                                                               | UDP video port and codec (`h264` / `h265`; the latter is rejected at startup).    |
| `[mavlink]`      | `port`                                                                                                                        | UDP port for the MAVLink receiver.                                                |
| `[metrics]`      | `panel_latency_window_ms`, `log_latency_window_ms`                                                                            | Sample windows for the HUD panel and the per-second log line.                     |
| `[video.xr]`     | `visible`, `placement`, `layer_type`, `scale`, `depth`, `x_offset`, `y_offset`, `pitch`, `yaw`, `roll`, `radius`, `source_horizontal_fov_deg`, `source_vertical_fov_deg`, `padded_sphere_color` | Video composition-layer placement and shape in XR. |
| `[hud.metrics]`  | Same panel fields as above, minus the source-FOV / padded-sphere-color pair (HUD layers never use equirect).                  | Metrics HUD panel placement and shape in XR.                                      |

The CLI flags `--flatmode`, `--quit-after SECS`, `--video-codec h264|h265`,
`--force-config`, and `--help` are documented in `cli.h` and override
the corresponding TOML values where they apply.

### Cleanup needed

The section structure has accumulated some inconsistencies that are
worth straightening out before the configurable surface grows:

- **Inconsistent panel paths.** The video panel layout lives under
  `[video.xr]`, but the metrics panel layout lives under
  `[hud.metrics]`. Both are HUD panels in the same sense (they share
  `PanelConfig`); they should probably both live under a single
  `[hud.<name>]` tree (e.g. `[hud.video]` and `[hud.metrics]`), with
  the `[video]` section reserved for transport / codec concerns.
- **`[app]` is the catch-all.** It currently holds only `flatmode`,
  while transport / mavlink / metrics live in their own sections. As
  more app-level options accumulate (CLI overrides currently bypass
  the TOML for `quit_after_sec`, log toggles, etc.) the `[app]`
  section is the natural place for them.
- **Legacy alias.** `[app] windowed` is still accepted as a legacy
  alias for `[app] flatmode` ([config.cc](../../src/app/config.cc:259)).
  Once nothing in the wild relies on it, drop the alias.

### Designed-in but not surfaced yet

The `AppConfig` struct and the runtime already honor several settings
that the TOML parser does not yet read. Wiring them up is purely a
parser change in [config.cc](../../src/app/config.cc); the runtime
side is in place.

- **`[metrics] log_enabled`** (new, requested). The scheduler already
  has a `ScheduleConfig::log_enabled` flag that gates the per-second
  `SnapshotLogger::publish` line, but `Gargoyle::run_with_renderer`
  hardcodes it to `true`. Surfacing it as a TOML key is the simplest
  way to silence the snapshot log without raising the global spdlog
  level.
- **`[metrics] panel_enabled`.** Same shape: the metrics HUD panel
  publication is currently hardcoded on. A TOML key would let the
  HUD be disabled for low-overhead runs.
- **`[metrics]` other intervals.** `drain_interval`, `log_interval`,
  `metrics_panel_interval`, `metrics_panel_rate_interval` are all
  hardcoded defaults inside `ScheduleConfig`. Adding TOML keys for
  them is mechanical.
- **MAVLink panel visibility.** `hud::HudConfig::mavlink_visible` is
  toggled by the `T` key in flatmode but is not read from TOML.

Other knobs that are wired in code but not exposed:

- Decoder pump queue capacity (64), decoded-frame slot count (8), and
  access-unit pool size (96) are compile-time constants in
  [ffmpeg_decoder.cc](../../src/video/decoder/ffmpeg_decoder.cc) and
  [access_unit_buffer.h](../../src/video/access_unit_buffer.h).
- Frame-trace sample channel capacity (512) is in
  [metrics/constants.h](../../src/metrics/constants.h).
- Frame-latency aggregator window capacity (1024 samples) is in
  [metrics/domain/video.h](../../src/metrics/domain/video.h).

## Audio pipeline

`src/audio/` is a skeleton intended to mirror the video pipeline shape
when audio is implemented. There is no UDP socket bound for audio, no
decoder, and no output device wiring.

```mermaid
classDiagram
    class AudioPipeline {
        +on_packet(PacketView) noexcept
        +take_latest_frame() unique_ptr~AudioFrame~
    }
    class AudioDecoder~T~ {
        <<concept>>
        +submit(EncodedAudio) bool
        +take_latest_frame() unique_ptr~AudioFrame~
        +flush() void
        +shutdown() void
    }
    class RtpDepayloader~Sink~ {
        <<placeholder>>
    }
    class EncodedAudio {
        +bytes
        +rtp_timestamp
        +receive_time
    }
    class AudioFrame {
        +frame_id
        +sample_rate
        +channels
        +pcm
    }
    AudioPipeline ..> RtpDepayloader : will own
    AudioPipeline ..> AudioDecoder : will own
    RtpDepayloader ..> EncodedAudio : emits
    AudioDecoder ..> AudioFrame : produces
```

The intended flow when implemented:

```
UDP -> rtp::parse_header -> opus::RtpDepayloader -> EncodedAudio
    -> OpusDecoder (libopus on PC, MediaCodec on Android)
    -> AudioFrame (PCM)
    -> platform output thread (WASAPI / PulseAudio / AAudio)
```

RFC 7587 (Opus over RTP) is one packet per RTP payload with no
aggregation or fragmentation, so the depayloader is simpler than the
video equivalent: there is no parameter-set tracking and no access-unit
assembly. The decoder is configured up front (sample rate, channel count)
rather than from in-stream metadata.

See [audio_pipeline.h](../../src/audio/audio_pipeline.h),
[audio_types.h](../../src/audio/audio_types.h),
[audio_decoder.h](../../src/audio/audio_decoder.h), and
[opus/depayloader.h](../../src/audio/opus/depayloader.h) for the existing
stub headers.

## MAVLink (intended shape)

MAVLink ingest is bound but unparsed. The `Gargoyle` constructor creates
a `net::UdpReceiver<NoopPacketHandler>` on `config.mavlink_port`
(default 14550), and the receiver runs but drops every datagram on the
floor. The receiver still increments packets / bytes counters, which is
why the metrics layer reports MAVLink Kbps despite there being no
parser.

The intended shape mirrors the video pipeline:

```
UDP -> mavlink parser (mavlink_parse_char, byte by byte)
    -> typed message handler per msgid
    -> double-buffered Telemetry state
    -> HUD MAVLink panel + per-source latency / link metrics
```

The parser would be a value type held by a `MavlinkPipeline` analog to
`VideoPipeline`, the receiver's packet handler would feed it, and the
HUD's `HudState` would carry a `mavlink::Telemetry const*` alongside
the existing `MetricsPanelModel*` (the field is already commented in
[hud_state.h](../../src/hud/hud_state.h)). The MAVLink-driven HUD
panels referenced in [hud.md](hud.md) (artificial horizon, attitude
tapes, battery, GPS, RSSI) plug in as `HudPanel` implementations
reading from the telemetry pointer.

### Messages the HUD will care about

The first cut of the HUD only needs a small subset of the MAVLink
common dialect:

| MAVLink message                 | Fields used                                           | HUD widget                                          |
|---------------------------------|-------------------------------------------------------|-----------------------------------------------------|
| `HEARTBEAT` (0)                 | sysid, mav_type, base_mode, custom_mode, system_status| Link liveness, arm state, flight mode               |
| `SYS_STATUS` (1)                | voltage, current (fallback if 147 absent)             | Battery panel (fallback)                            |
| `GPS_RAW_INT` (24)              | fix_type, satellites_visible, hdop                    | GPS fix indicator                                   |
| `ATTITUDE` (30)                 | roll, pitch, yaw, rates                               | Artificial horizon                                  |
| `GLOBAL_POSITION_INT` (33)      | alt, relative_alt, vx, vy, vz                         | Altitude / vertical-speed tapes                     |
| `VFR_HUD` (74)                  | airspeed, groundspeed, heading, climb                 | Heading tape, speed tape                            |
| `RADIO_STATUS` (109)            | rssi, remrssi, rxerrors, fixed                        | RSSI / link-quality panel                           |
| `BATTERY_STATUS` (147)          | voltages, current_battery, battery_remaining          | Battery panel                                       |

Additional OpenHD-specific link-stats messages are listed in the
verification section below.

### OpenHD-specific behavior to confirm

The items below were carried over from earlier design notes. They were
not derived from this codebase or from runtime observation, so they
should be verified against the live OpenHD ground station and / or
the OpenHD source repository before implementation commits to them.

- **Multiple sysids on the same UDP port.** Earlier notes claim
  OpenHD multiplexes sysid 1 (flight controller), 100 (OpenHD ground
  unit) and 101 (OpenHD air unit) into the same MAVLink stream, with
  the parser routing messages to per-source sub-structs.
- **Aggregated datagrams.** Earlier notes claim one UDP datagram may
  carry several MAVLink frames back to back (OpenHD packs up to
  ~1024 bytes per datagram). If true, the parser must loop over every
  byte of the datagram, not assume one frame per packet.
- **OpenHD dialect messages.** Earlier notes reference an
  `OPENHD_STATS_*` family (wifibroadcast link stats, video FEC stats,
  camera status, version) that lives only in the OpenHD MAVLink fork.
  If they exist as described and we want to surface them, the
  vendored MAVLink should be the OpenHD fork
  (`github.com/OpenHD/mavlink`) rather than upstream
  `mavlink/c_library_v2`.

Each of these would meaningfully change the parser design, so a short
pass against `qopenhd` / the OpenHD ground unit's traffic and the
OpenHD MAVLink XML is the right first step before writing any code.

## Reading order

If this is your first time in the codebase, the suggested order is:

1. This document, for the module map and threading picture.
2. [video_pipeline.md](video_pipeline.md), which covers the longest
   compile-time-composed chain in the codebase.
3. [render.md](render.md), for the renderer concept, composition layer
   strategy, and the geometric-algebra-based sphere math.
4. [hud.md](hud.md), for the canvas / panel model.
5. [metrics.md](metrics.md), for the lock-free flow from frame trace to
   on-screen overlay.
6. [platform_android.md](platform_android.md), if you are looking at the
   Android port slot.
