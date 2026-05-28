# OpenHD-XR (Gargoyle)

> In Neal Stephenson's *Snow Crash*, "Gargoyles" are a subculture of people
> who wear portable computer equipment, sensors, and goggles to stay
> perpetually connected to the Metaverse while moving through the physical
> world.

A VR-native ground-station front-end for [OpenHD](https://github.com/OpenHD/OpenHD).
It binds to the RTP video stream and MAVLink telemetry that an OpenHD ground
unit emits on the local network, decodes the video with hardware
acceleration, and presents it in VR through OpenXR composition layers,
alongside a metrics HUD. A windowed (non-XR) renderer is included as a
development aid.

## Status

This is a single-person project built under tight time constraints, which
shows in the trade-offs: rapid iteration was favored over thorough testing
and exhaustive design. What that means in practice:

- **Windows is the only validated target.** The Windows + OpenXR + OpenGL +
  FFmpeg/d3d11va path has been exercised end to end. A Quest 3 over Link
  against SteamVR is the primary test setup.
- **Linux builds are configured but untested.** The vaapi + DMA-BUF + EGL
  interop path is written with help from Claude, but compilation has not been tested and the application thus not run on Linux.
- **Android is not implemented.** Decoder and video-texture selection
  headers `#error` on `__ANDROID__`. The design slot exists; the code does
  not. See [docs/architecture/platform_android.md](docs/architecture/platform_android.md).
- **MAVLink is received but not parsed.** The UDP socket is bound and
  packets are counted, but there is no parser, no telemetry state, and no
  telemetry HUD yet.
- **Audio is a header-only skeleton.** No socket, decoder, or output.
- **H.265 is not wired.** `--video-codec h265` is accepted by the CLI but
  rejected at startup; only the H.264 depayloader exists.
- **The spherical video mapping is visually incorrect.** The
  geometric-algebra equirect path is integrated but currently renders more
  like a cylinder than a true sphere patch.

## Features

- OpenXR composition-layer rendering (projection + quad / cylinder /
  equirect / equirect2 layers), runtime layer-type selection per panel.
- Hardware-accelerated H.264 decode (d3d11va on Windows, vaapi on Linux).
- A windowed `FlatRenderer` (SDL3 + OpenGL) for headset-free iteration.
- A metrics HUD: per-stage latency histograms, network throughput, decoder
  and link counters, sparkline graphs, all aggregated off the render thread.
- Lowest-practical-latency pipeline: drop-to-newest at every queue boundary,
  no jitter buffer, lock-free cross-thread hand-offs.
- TOML configuration written next to the executable, overridable by CLI
  flags.

## Documentation

Developer documentation lives under [docs/](docs/):

- [docs/README.md](docs/README.md) - documentation index and glossary.
- [docs/architecture/](docs/architecture/) - per-subsystem architecture
  (video pipeline, render, HUD, metrics, Android intent) with diagrams.
- [docs/design.md](docs/design.md) - project-wide conventions (error model,
  hot-path rules, logging).

Start with [docs/architecture/README.md](docs/architecture/README.md) for
the module map, threading model, and lifecycle.

## Repository layout

```
OpenHD-XR/
  CMakeLists.txt            top-level build
  CMakePresets.json         configure/build presets (Windows + Linux)
  cmake/find_ffmpeg.cmake   FFMPEG_ROOT then pkg-config resolution
  src/                      C++23 sources (see docs/architecture)
  tests/                    doctest unit tests
  tools/gs-simulate.py      synthetic OpenHD ground station for dev
  vendor/                   dependencies (git submodules + vendored glad)
  docs/                     developer documentation
```

## Building

### Prerequisites

- A C++23 compiler. On Windows, MSVC (the presets invoke `cl.exe`); on
  Linux, GCC 12+ or Clang 15+.
- [CMake](https://cmake.org/) 4.3 or newer.
- [Ninja](https://ninja-build.org/) (the presets use the Ninja generator).
- Git (the build pulls vendored dependencies as submodules).
- Optionally, FFmpeg development libraries for hardware decode (see below).
- An installed OpenXR runtime to run in XR mode (e.g. SteamVR, the Meta PC
  app). Not needed for `--flatmode` or for building.

### Clone with submodules

Most dependencies are git submodules, so clone recursively:

```sh
git clone --recurse-submodules <repo-url>
# or, if already cloned:
git submodule update --init --recursive
```

### Dependencies

Vendored as git submodules under `vendor/` (see [.gitmodules](.gitmodules)),
all built statically and linked into the binary:

| Submodule              | Purpose                                            |
|------------------------|----------------------------------------------------|
| `vendor/SDL`           | Windowing + GL context for the flat renderer (SDL3).|
| `vendor/OpenXR-SDK`    | OpenXR loader (static).                            |
| `vendor/spdlog`        | Logging backend.                                   |
| `vendor/tomlplusplus`  | TOML config parsing.                               |
| `vendor/hdrhistogram-c`| HDR histograms for latency percentiles.            |
| `vendor/doctest`       | Unit-test framework.                               |

**glad is vendored, not a submodule.** The generated OpenGL / WGL / GLX
loader is checked directly into `vendor/glad/` because it is generated
output, not upstream source. It was produced with the
[glad2](https://gen.glad.sh/) generator for `gl=4.6` (core), `wgl=1.0`,
`glx=1.4`, with the `WGL_NV_DX_interop2`, `WGL_ARB_create_context`, and
`GLX_ARB_create_context` extensions and the loader option enabled. The
exact generator configuration and a regeneration command are documented in
[vendor/glad/README.md](vendor/glad/README.md); regenerate and re-commit
only when the GL surface needs to change.

### FFmpeg (optional, for hardware decode)

FFmpeg is consumed externally rather than vendored. CMake's
[find_ffmpeg.cmake](cmake/find_ffmpeg.cmake) resolves it in this order:
`FFMPEG_ROOT` (CMake var or environment variable), then `pkg-config`. If
neither resolves, the build still completes and `FfmpegDecoder` falls back
to an unavailable stub (the app runs and shows "waiting for stream", which
is useful for iterating on rendering and HUD without a decoder).

**Windows.** Download a prebuilt shared-libs archive (BtbN's
`ffmpeg-master-latest-win64-gpl-shared` works) and point `FFMPEG_ROOT` at
the extracted directory:

```cmd
set FFMPEG_ROOT=C:\path\to\ffmpeg-master-latest-win64-gpl-shared
```

The build copies the FFmpeg DLLs from `%FFMPEG_ROOT%\bin` next to
`gargoyle.exe` as a post-build step.

**Linux.** Install the system dev packages; `pkg-config` picks them up with
no environment variable:

```sh
sudo apt install libavcodec-dev libavutil-dev libswscale-dev libavformat-dev
# for the vaapi + DMA-BUF + EGL interop path:
sudo apt install libva-dev libegl-dev libgl-dev libopenxr-loader1 libopenxr-dev
```

### Configure and build

The project uses CMake presets. There are no wrapper scripts; invoke CMake
directly.

```sh
# Windows (from a Developer Command Prompt so cl.exe is on PATH)
cmake --preset win-x64-debug
cmake --build --preset win-x64-debug

# Linux
cmake --preset linux-release
cmake --build --preset linux-release
```

Available presets: `win-x64-debug`, `win-x64-release`, `win-x64-dist`
(RelWithDebInfo), `linux-debug`, `linux-release`. Build output lands in
`out/build/<preset>/`, and the executable in `out/build/<preset>/bin/`.

### Tests

Unit tests (doctest) build by default (`GARGOYLE_BUILD_TESTS=ON`) and are
registered with CTest:

```sh
ctest --preset win-x64-debug          # or run the binary directly:
out/build/win-x64-debug/bin/gargoyle_tests
```

To skip building tests, configure with `-DGARGOYLE_BUILD_TESTS=OFF`.

## Running

```sh
# XR mode (requires an OpenXR runtime + headset)
out/build/win-x64-debug/bin/gargoyle.exe

# Flat mode (SDL window, no headset needed)
out/build/win-x64-debug/bin/gargoyle.exe --flatmode
```

### Command-line flags

| Flag                   | Effect                                                          |
|------------------------|-----------------------------------------------------------------|
| `--flatmode`           | Render into an SDL window instead of an XR session.             |
| `--quit-after SECS`    | Exit after N seconds (`0` = run until closed). Useful for CI.   |
| `--video-codec h264\|h265` | Select codec. `h265` is rejected at startup (not wired).    |
| `--force-config`       | Overwrite `gargoyle.toml` with compiled-in defaults.            |
| `--help`               | Print usage and exit.                                           |

### Configuration

On first run (or with `--force-config`) the app writes `gargoyle.toml` next
to the executable and loads it on every subsequent run; CLI flags override
the file. The file controls video / MAVLink ports, codec, the metrics
windows, and per-panel XR layout (placement, scale, curvature, layer type).
See the Configuration section of
[docs/architecture/README.md](docs/architecture/README.md) for the full
schema and the cleanup the section structure still needs.

In flat mode, `M` toggles the metrics overlay and `T` toggles the
(not-yet-implemented) MAVLink overlay; `Esc` quits.

## Local development without OpenHD hardware

[tools/gs-simulate.py](tools/gs-simulate.py) stands in for an OpenHD ground
station so you can develop without a real air/ground link. It starts two
streams to the target IP:

- **Video:** a GStreamer pipeline encodes a webcam (or other video source)
  to H.264 and sends it as RFC 6184 RTP on UDP `:5600`, matching OpenHD's
  defaults (payload type 96, 1440-byte MTU, SPS/PPS on every IDR).
- **Telemetry:** pymavlink sends `HEARTBEAT` and `ATTITUDE` at 10 Hz on UDP
  `:14550`.

Requirements: GStreamer (`gst-launch-1.0` on PATH) and `pip install
pymavlink`.

```sh
# stream to a local PC build
python tools/gs-simulate.py --ip 127.0.0.1

# stream to a headset / another machine on the network
python tools/gs-simulate.py --ip 192.168.1.50
```

Useful flags: `--video-src` (GStreamer source element), `--bitrate`,
`--keyframe-interval`, `--fps`, and `--packetizer` (`gst` = SPS/PPS per IDR,
`raw` = SPS/PPS once per second). Run with `--help` for the full list.

Note: the video stream is the useful part today, since the app does not yet
parse the MAVLink telemetry the simulator sends.

## Platform / build matrix

| OS                   | Entry        | OpenXR binding | Decoder          | GPU interop to GL           | Status                 |
|----------------------|--------------|----------------|------------------|-----------------------------|------------------------|
| Windows 10/11        | `main`       | GL             | FFmpeg + d3d11va | WGL_NV_DX_interop2          | Validated              |
| Linux                | `main`       | GL             | FFmpeg + vaapi   | EGL image + DMA-BUF         | Not compiled, untested |
| Android (Quest/PICO) | NativeActivity | GLES         | AMediaCodec      | AHardwareBuffer -> EGL image | Not implemented        |

OpenGL (and OpenGL ES on Android) is the single rendering backend across all
targets: OpenXR supports it everywhere via `XR_KHR_opengl_enable` /
`XR_KHR_opengl_es_enable`, and the render code stays identical apart from the
GPU-interop path. Platform-specific types (decoder, video texture) are
selected at compile time, not at runtime.

## Language and style

C++23 throughout, top-level namespace `gargoyle`. Types are `PascalCase`;
functions, methods, and variables are `snake_case`; files are
`snake_case.{h,cc}`. Generally east-const style. 
The codebase avoids exceptions for control flow, virtual dispatch on hot paths, and allocations on the per-frame path; the
reasoning is documented in [docs/design.md](docs/design.md). 

## Useful resources:
- [OpenGL 4.6 reference card](https://www.khronos.org/files/opengl46-quick-reference-card.pdf)
- [OpenXR spec](https://www.khronos.org/registry/OpenXR/specs/1.0/html/xrspec.html)
- [C++ Low-level Optimizations](https://simplifycpp.org/books/minibooklet/mini_booklet_CPP_Low_Level_Optimization.pdf) 
