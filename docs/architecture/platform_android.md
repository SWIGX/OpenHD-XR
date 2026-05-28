# Platform: Android

Android support is **not implemented**. This document describes the slots
in the codebase that are reserved for an Android backend and the design
the existing scaffolding implies, so that a future port has a single
place to start from.

The PC code (Windows + Linux) is structured to make this addition
non-invasive: the decoder, the video texture interop, and the renderer
graphics binding are all selected at compile time through
`#if defined(__ANDROID__)` switches in single-purpose header files.
Adding Android means filling those slots, not refactoring callers.

## Status

- No Android source files exist in this repository.
- The build system has no Android configuration (no Gradle wrapper,
  no `android/` directory, no `CMakePresets.json` Android entry).
- `decoder_select.h` `#error`s on `__ANDROID__`, and
  `selected_video_texture.h` `#error`s on any non-Windows / non-Linux
  platform. Both are deliberate signposts: build attempts on Android
  fail loudly until those headers are extended.
- Pure PC dependencies (FFmpeg, SDL3, WGL or EGL for desktop) would need
  to either be conditioned out of the Android build or replaced by their
  Android equivalents (MediaCodec, NativeActivity, EGL on Android, no
  SDL).

## Reserved slots

```mermaid
flowchart TB
    subgraph PC["Today: PC"]
        SelD_PC["video/decoder/decoder_select.h<br/>#if __ANDROID__: #error<br/>else: FfmpegDecoder"]
        SelT_PC["render/interop/selected_video_texture.h<br/>#if WIN32: D3D11GlInteropTexture<br/>#elif linux: DmaBufEglTexture<br/>#else: #error"]
        Bind_PC["render/xr_renderer.cc<br/>create_xr_gl_context (WGL impl)"]
        Entry_PC["main.cc (main(argc, argv))"]
    end

    subgraph A["Intended: Android"]
        SelD_A["#if __ANDROID__: MediaCodecDecoder"]
        SelT_A["AHardwareBufferEglTexture<br/>(GL_TEXTURE_EXTERNAL_OES)"]
        Bind_A["EGL on Android,<br/>XR_KHR_opengl_es_enable binding"]
        Entry_A["NativeActivity / android_native_app_glue<br/>main_android.cc"]
    end

    SelD_PC -.intended replacement.-> SelD_A
    SelT_PC -.intended replacement.-> SelT_A
    Bind_PC -.intended replacement.-> Bind_A
    Entry_PC -.intended replacement.-> Entry_A
```

The four pieces that must be added or extended:

| Slot                                                                                                  | Today                                                                                  | Intended Android replacement                                                                            |
|-------------------------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------|
| [decoder_select.h](../../src/video/decoder/decoder_select.h)                                          | `FfmpegDecoder` (PC); `#error` on `__ANDROID__`.                                       | `MediaCodecDecoder` satisfying `VideoDecoder`.                                                          |
| [selected_video_texture.h](../../src/render/interop/selected_video_texture.h)                         | `D3D11GlInteropTexture` (Win) / `DmaBufEglTexture` (Linux).                            | `AHardwareBufferEglTexture` satisfying `VideoTexture`.                                                  |
| OpenXR GL graphics binding (currently inlined into `xr_renderer.cc` + `gl_context_xr_win32.cc`)       | `XrGraphicsBindingOpenGLWin32KHR` / `...XlibKHR`.                                      | `XrGraphicsBindingOpenGLESAndroidKHR` plus an EGL context on Android.                                   |
| Application entry (`src/main.cc`)                                                                     | Plain `int main(int, char**)` linked into the `gargoyle` executable.                   | `android_main` (NativeActivity / android_native_app_glue), instantiating the same `Gargoyle` object.    |

## Existing constraints the code already encodes

Several decisions baked into the PC code anticipate Android:

- **OpenGL (not Vulkan)**. The renderer is GL 4.6 core on PC; the same
  shaders are intended to compile as GLSL ES 3.2 on Android. OpenXR
  supports `XR_KHR_opengl_es_enable` on every relevant Android
  runtime.
- **`VideoTexture` flip_y abstraction**. `D3D11GlInteropTexture`
  returns `flip_y() == true`; `DmaBufEglTexture` returns `false`.
  Android's `GL_TEXTURE_EXTERNAL_OES` will report whichever orientation
  the codec produces, and the existing shader path in `VideoQuad`
  already applies the flip per the concept's report.
- **`texture_target` is a runtime value**. `VideoQuad::draw` takes the
  target as a parameter, so the same draw call works whether the bound
  texture is `GL_TEXTURE_2D` (Windows / Linux) or
  `GL_TEXTURE_EXTERNAL_OES` (Android EGLImage).
- **`HardwareFrameHandle` variant is extensible**. Adding
  `AhbFrameHandle { void* buffer; FrameLease owner; ... }` is purely
  additive; the variant grows by one alternative and the renderer
  branches on `pixel_format` (or on `holds_alternative`) as it already
  does today.
- **Pool / queue capacities are compile-time constants**. They are
  defined in headers visible to all builds, so Android-specific tuning
  is a `#if defined(__ANDROID__)` override rather than a fork.

## Intended Android decoder

`MediaCodecDecoder` would be the third concrete satisfier of
`video::VideoDecoder`. The general shape:

- Configure with `MIME_VIDEO_AVC` / `MIME_VIDEO_HEVC`, the captured
  SPS/PPS as `csd-0`/`csd-1`, and `KEY_LOW_LATENCY` enabled (API 30+).
- Output to an `ImageReader` producing `AHardwareBuffer`s (API 29+),
  or to a `Surface`-backed `SurfaceTexture` as a fallback.
- Submit access units via the `AccessUnit` types from the existing
  pipeline. The Annex-B buffer the depayloader already produces is
  exactly what MediaCodec expects for input.
- Maintain the same slot-pool / drop-to-newest semantics. MediaCodec's
  async output callback runs on the codec's internal thread; in this
  codebase that thread plays the role of the FFmpeg pump thread.
- The `DecodedFrame::hardware_handle` variant gains an
  `AhbFrameHandle { AHardwareBuffer* buffer; FrameLease owner; }`
  alternative.

```mermaid
sequenceDiagram
    participant Depay as VideoPipeline.on_access_unit
    participant Q as BlockingSpscQueue<AU,64>
    participant Pump as MediaCodec async callback<br/>(codec-owned thread)
    participant MC as AMediaCodec
    participant IR as ImageReader / AHardwareBuffer
    participant Render as Render thread

    Depay->>Q: try_push(AccessUnit)
    Note over Pump: wait_pop returns
    Pump->>MC: queueInputBuffer(AU bytes)
    MC-->>Pump: output buffer ready (async)
    Pump->>IR: acquireNextImage yields AHardwareBuffer
    Pump->>Pump: build DecodedFrame with AhbFrameHandle
    Pump->>Render: publish slot
    Note over Render: take_latest_frame yields AhbFrameHandle
```

The Android pump thread is conceptually identical to the FFmpeg pump
thread in [video_pipeline.md](video_pipeline.md): one thread runs the
codec API, publishes filled slots into a fixed ring, and the render
thread drains to newest.

## Intended Android video texture

`AHardwareBufferEglTexture` would wrap the EGL import path:

```
AHardwareBuffer -> eglGetNativeClientBufferANDROID
                -> eglCreateImageKHR (EGL_NATIVE_BUFFER_ANDROID)
                -> glEGLImageTargetTexture2DOES (GL_TEXTURE_EXTERNAL_OES)
```

API surface (concept satisfied by both PC backends, see
[render.md](render.md)):

- `update(DecodedFrame&)` extracts the `AhbFrameHandle`, imports the
  current buffer into an `EGLImageKHR`, and binds it to the GL texture
  target.
- `texture_target()` returns `GL_TEXTURE_EXTERNAL_OES`. The HUD
  shaders sample regular 2D textures and do not need to change; the
  video shader uses the target argument supplied by `VideoQuad::draw`.
- `lock()` / `unlock()` are no-ops (the source buffer is held alive by
  the `FrameLease` inside `AhbFrameHandle`).
- `flip_y()` reflects whatever MediaCodec produces (typically `false`).

## OpenXR graphics binding

PC uses `XR_KHR_opengl_enable`. Android requires `XR_KHR_opengl_es_enable`
and a different graphics binding struct
(`XrGraphicsBindingOpenGLESAndroidKHR` with the EGL display, config, and
context). The PC code currently inlines the binding in
[xr_renderer.cc](../../src/render/xr_renderer.cc) and
[gl_context_xr_win32.cc](../../src/render/gl_context_xr_win32.cc).

A natural refactor when Android lands is to extract a
`xr_graphics_binding.h` concept and let the build select an
implementation, in the same shape as `decoder_select.h` and
`selected_video_texture.h`:

```mermaid
classDiagram
    class XrGraphicsBinding~T~ {
        <<concept (planned)>>
        +create_context(req) GlContextHandle
        +populate_binding(out) bool
        +swapchain_format() int64
    }
    class GlBindingWin32 {
        +WGL + HDC + HGLRC
    }
    class GlBindingXlib {
        +GLX context + Display*
    }
    class GlBindingAndroid {
        +EGL + ES 3.2
        +OpenGL ES surface
    }
    GlBindingWin32 ..|> XrGraphicsBinding
    GlBindingXlib ..|> XrGraphicsBinding
    GlBindingAndroid ..|> XrGraphicsBinding
```

`XrRenderer` would call into the selected binding to produce its GL
context and the graphics-binding struct passed into `xrCreateSession`,
exactly as the rest of `XrRenderer` does today.

## Entry point

Android applications do not have a `main` in the traditional sense.
The conventional shape:

- `android/` Gradle project wrapping the `src/` CMake build via the NDK.
- `NativeActivity` (Meta and PICO both ship samples that use this) calls
  into a C entry point (`android_main`) provided by
  `android_native_app_glue`.
- `android_main` constructs an `app::AppConfig`, an `app::Gargoyle`, and
  runs the same `Gargoyle::run` that the PC entry point invokes.
- The Android `Gargoyle` build replaces `FlatRenderer` with a no-op or
  removes it entirely (`--flatmode` is meaningless without a window
  system). Conditional compilation around `run_with_renderer<FlatRenderer>`
  is the simplest path.

## Settings storage

Android's security model forbids writing to the APK install directory.
The PC build writes `gargoyle.toml` next to the executable
([config.cc](../../src/app/config.cc) `get_executable_directory`).
The Android equivalent must use internal app storage
(`/data/data/<package>/files/`), which is obtained at runtime through
the activity or `AAssetManager` rather than from the executable path.

The simplest addition is a `Platform::config_dir()` accessor that the
config loader queries instead of calling `get_executable_directory()`
directly. Today there is no `Platform` abstraction; introducing one is
a prerequisite for the Android port.

## Suggested first milestones

If a future contributor picks this up:

1. **Get a colored quad on a Quest/PICO via OpenXR**. Add the Gradle
   project, `android_main`, and a minimal `XrRenderer` graphics binding
   that satisfies `XR_KHR_opengl_es_enable`. No video, no HUD. This
   exercises the entry-point + OpenXR + GLES + extension wiring without
   any of the pipeline.
2. **`MediaCodecDecoder` + slot pool**. Implement the decoder concept
   end to end. Verify with the existing UDP receiver and H.264
   depayloader by playing into the pipeline from a known-good test
   stream.
3. **`AHardwareBufferEglTexture`**. Wire the decoder output through the
   GLES interop into the existing renderer.
4. **HUD + metrics parity**. The HUD canvas writes only to a CPU buffer,
   so this is a GL upload swap (`glTexSubImage2D` on the upload path is
   identical between desktop GL and GLES).
5. **Settings location**. Introduce `Platform::config_dir()` and route
   `load_config` through it.

Each step is incrementally testable on a single headset without needing
the entire port to land first.

## Considerations to verify before starting

The items below came out of an early AI-driven investigation of the
Android/OpenXR stack and have not been checked against current OpenXR /
Android documentation or live devices. They are listed here so a future
contributor can investigate them first, before committing to a port plan.

- **`XR_KHR_loader_init_android` may be required before any `xr*` call.**
  The OpenXR Android loader has historically refused to operate until
  `xrInitializeLoaderKHR` has been called with the `JNIEnv` and
  `jobject` (`android_app->activity->vm` and `->clazz`). If that is
  still the case, the very first call in `android_main`, before any
  other OpenXR entry point, must be the loader-init shim. Confirm
  against the current `OpenXR-SDK-Source` Android docs and the
  vendor's (Meta / PICO) sample apps before structuring the entry
  point.
- **`AndroidManifest.xml` essentials.** The typical headset-app manifest
  declares the `INTERNET` permission (for the UDP sockets),
  `<uses-feature android:name="android.hardware.vr.headtracking">`, a
  `NativeActivity` with `android:hasCode="false"` and the launcher /
  VR intent categories, plus the meta-data entry pointing
  `android.app.lib_name` at the compiled `.so`. Worth cross-checking
  with current Meta / PICO sample manifests and the headset's store
  / signing requirements before committing to a layout.
- **`glad` covering both desktop GL and GLES.** The current GL loader
  is generated for desktop GL 4.6 plus WGL/GLX. The intended Android
  build would either regenerate `glad` to also cover GLES 3.2, or
  swap the loader at compile time. Either path is workable; the
  choice has knock-on effects on the shader sources in `VideoQuad`
  and `HudRenderer`, which today are GLSL 460 core and would need a
  GLSL ES 320 variant on Android.

## Cross-references

- Decoder concept and slot pool semantics: [video_pipeline.md](video_pipeline.md),
  sections "Components", "Decode path", "Adding a new decoder".
- Video texture concept and per-platform interop: [render.md](render.md),
  section "Video texture and submit path".
- High-level renderer requirements: [render.md](render.md), section
  "Renderer concept".
- Configuration source: [README.md](README.md), section
  "Configuration".
