# OpenHD-XR (Codename Gargoyle)

> In Neal Stephenson's *Snow Crash*,
> "Gargoyles" are a subculture of people who wear portable computer equipment, sensors, and goggles to stay perpetually connected to the Metaverse while moving through the physical world.

A VR-native frontend for OpenHD ground stations.
Based on what is emitted in OpenHD's `ohd_video` and `ohd_telemetry` modules (OpenHD ground station mode).
Receives the RTP video stream and MAVLink telemetry, decodes locally, and presents in VR via OpenXR composition layers.

## Target features

- Windows, Linux and Android support
- MAVLink telemetry ingest
- Hardware-accelerated decode via FFmpeg (d3d11va on Windows, vaapi on Linux)
- Quad and cylindrical composition layers, user-switchable at runtime
- Metrics HUD (CPU, GPU, network, latency) with fixed time window aggregation for stable readings
- Telemetry HUD (artificial horizon, altitude, speed, battery, GPS fix, RSSI)

## 2. Target Platforms & Build Strategy

### 2.1 Rendering API

OpenGL (desktop) / OpenGL ES 3.2 (Android, later) for all targets.
- OpenXR supports GL on all relevant runtimes via `XR_KHR_opengl_enable` and `XR_KHR_opengl_es_enable`
- Same render code across Windows, Linux, and Android; Android becomes a swap of GL→GLES headers plus interop path

### 2.2 Build matrix

| OS                   | Entry          | OpenXR binding | Decoder          | GPU interop to GL           |
|----------------------|----------------|----------------|------------------|-----------------------------|
| Windows 10/11        | `main`         | GL             | FFmpeg + d3d11va | WGL_NV_DX_interop2          |
| Linux                | `main`         | GL             | FFmpeg + vaapi   | EGL image + DMA-BUF         |
| Android (Quest/Pico) | NativeActivity | GLES           | AMediaCodec      | AHardwareBuffer → EGL image |

Platform-specific types are selected at compile time by build configuration.

### 2.3 Build system

- CMake 4.3+ for all native builds (Windows, Linux)
- Git submodules for vendored dependencies (SDL3, OpenXR-SDK, spdlog, doctest, glad, mavlink)
- FFmpeg consumed externally on PC: `FFMPEG_ROOT` (Windows: prebuilt archive) or `pkg-config` (Linux: system `libavcodec-dev`/`libavutil-dev`/`libswscale-dev`/`libavformat-dev`)
- Other Linux system packages which might be relevant: `libva-dev`, `libegl-dev`/`libgl-dev`, `libopenxr-loader1`/`libopenxr-dev`
- Gradle + Android NDK r27+ added for Android builds, wrapping the same CMake `src/` directory

### 2.4 Language & style
- C++23
- Naming:
  - Types: `PascalCase`
  - Functions, methods, variables: `snake_case`
  - Member variables: no prefix or suffix, use `this->` when needed for disambiguation
  - Files: `snake_case.h` / `snake_case.cc`
  - Namespaces: `snake_case`, top-level `gargoyle`
- Performance is important. Consider [C++ Low Level Optimizations](https://simplifycpp.org/books/minibooklet/mini_booklet_CPP_Low_Level_Optimization.pdf) 

## FFmpeg dependency

PC builds use FFmpeg for hardware video decode (d3d11va on Windows, vaapi
on Linux). Android builds will use AMediaCodec instead and skip FFmpeg
entirely.

CMake searches in this order: `FFMPEG_ROOT` (CMake var or env var), then
`pkg-config`. If neither resolves, the project still builds and
`FfmpegDecoder` falls back to its unavailable-stub branch.

### Windows

Download a prebuilt shared-libs archive (the BtbN
`ffmpeg-master-latest-win64-gpl-shared` builds work well), extract it, and
point `FFMPEG_ROOT` at the extracted directory:

```cmd
set FFMPEG_ROOT=C:\path\to\ffmpeg-master-latest-win64-gpl-shared
build.bat win-x64-debug
```

The build copies the FFmpeg DLLs from `${FFMPEG_ROOT}/bin` next to
`gargoyle.exe`.

### Linux

Install the system dev packages:

```sh
sudo apt install libavcodec-dev libavutil-dev libswscale-dev libavformat-dev
```

CMake picks them up via `pkg-config`. No env var needed.

## Something about GL dependencies

```
pip install glad2 
glad --out-path vendor/glad --api gl:core=4.6,wgl=1.0,glx=1.4 --extensions <all> c --loader
```

## Architecture

WORK-IN-PROGRESS

