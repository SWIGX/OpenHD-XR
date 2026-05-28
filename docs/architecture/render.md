# Render

The render subsystem turns a `video::DecodedFrame` into pixels on a display.
It comes in two flavors selected at startup: `XrRenderer` drives an OpenXR
session and submits composition layers to a head-mounted display;
`FlatRenderer` opens an SDL window and draws onto its framebuffer. Both
share the same OpenGL 4.6 core rendering core, the same HUD module, and the
same GPU-interop video texture type.

## Scope

| In scope                                                              | Out of scope                                                |
|-----------------------------------------------------------------------|-------------------------------------------------------------|
| `Renderer` concept and the two PC backends                            | D3D11 graphics binding (designed-in fallback, not present)  |
| Composition layer selection: flat / cylinder / equirect / equirect2   | Stereo / 3D video (source is monoscopic)                    |
| Sphere geometry math via geometric algebra                            | Foveation, dynamic resolution, MSAA                         |
| Video texture interop (D3D11<->GL on Windows, DMA-BUF<->EGL on Linux) | XR controller input, settings menu (not implemented)        |
| GPU timing capture                                                    | Refresh-rate management via `XR_FB_display_refresh_rate`    |

## Status

- Windows + OpenXR + GL is the only validated path. SteamVR with a Quest 3
  over Link is the primary test target.
- The Linux DMA-BUF / EGL interop file is written but the Linux build has
  not been compiled or run.
- A D3D11 sibling binding is mentioned in the legacy plan as a fallback if
  the GL->D3D shim adds measurable latency. None of that code has been
  written; the relevant slot is the absence of a `xr_graphics_binding_*`
  abstraction (the GL binding is inlined into `xr_renderer.cc` and
  `gl_context_xr_win32.cc`).
- The geometric-algebra spherical mapping is integrated end to end but
  does not produce a visually correct result yet. See "Geometric algebra"
  below.
- Curve / layer-type switching is driven by the TOML `layer_type` field;
  there is no on-headset controller input wired to change it at runtime.

## Renderer concept

Both backends satisfy `render::Renderer`
([renderer.h](../../src/render/renderer.h)):

```cpp
template <typename R>
concept Renderer = requires(R r, R const cr, video::DecodedFrame& frame,
                            hud::HudState const& hs) {
    { r.initialize() }              -> std::convertible_to<bool>;
    { r.wait_frame() }              -> std::same_as<bool>;
    { r.submit_video_frame(frame) } -> std::same_as<void>;
    { r.update_hud(hs) }            -> std::same_as<void>;
    { r.present_frame() }           -> std::same_as<void>;
    { cr.snapshot() }               -> std::same_as<MetricsSnapshot>;
    { cr.wants_to_quit() }          -> std::convertible_to<bool>;
    r.shutdown();
};
```

`app::run_render_loop` is templated on this concept and drives the
lifecycle without knowing which backend is running.

```mermaid
classDiagram
    class Renderer~R~ {
        <<concept>>
        +initialize() bool
        +wait_frame() bool
        +submit_video_frame(DecodedFrame&) void
        +update_hud(HudState) void
        +present_frame() void
        +snapshot() MetricsSnapshot
        +wants_to_quit() bool
        +shutdown() void
    }
    class XrRenderer {
        +XrRenderer(FrameTracePublisher, HudConfig)
        +initialize() bool
        +wait_frame() bool
        +submit_video_frame(DecodedFrame&) void
        +update_hud(HudState) void
        +present_frame() void
    }
    class FlatRenderer {
        +FlatRenderer(FrameTracePublisher, HudConfig)
        +initialize() bool
        +wait_frame() bool
        +submit_video_frame(DecodedFrame&) void
        +update_hud(HudState) void
        +present_frame() void
    }
    class XrContext {
        +create_instance() bool
        +select_system() bool
        +create_session(binding) bool
        +poll_events() bool
        +local_space() XrSpace
        +view_space() XrSpace
        +cylinder_supported() bool
        +equirect_v1_supported() bool
        +equirect_v2_supported() bool
    }
    class XrVideoSwapchain {
        +create(...) bool
        +update(DecodedFrame, clear_color) bool
        +matches(layout) bool
    }
    class XrHudSwapchain {
        +create(...) bool
        +update(pixels, w, h) bool
    }
    class VideoTexture~T~ {
        <<concept>>
        +initialize() bool
        +update(DecodedFrame&) bool
        +lock() bool
        +unlock() void
        +texture_id() uint32
        +texture_target() uint32
        +flip_y() bool
    }
    class VideoQuad {
        +draw(...) void
        +draw_rect(...) void
        +draw_equirect_rect(...) void
        +draw_waiting(...) void
    }
    class HudRenderer {
        +initialize(w,h) bool
        +update(HudState, HudConfig) void
        +draw(viewport_w, viewport_h) void
        +last_pixels() span
    }

    XrRenderer ..|> Renderer
    FlatRenderer ..|> Renderer
    XrRenderer *-- XrContext
    XrRenderer *-- XrVideoSwapchain
    XrRenderer *-- XrHudSwapchain
    XrRenderer *-- HudRenderer
    FlatRenderer *-- HudRenderer
    FlatRenderer *-- VideoQuad
    FlatRenderer ..> VideoTexture
    XrVideoSwapchain *-- VideoQuad
    XrVideoSwapchain ..> VideoTexture
```

## Render loop

`app::run_render_loop` is the per-frame driver, templated on the renderer
type and the frame source. It contains no graphics code.

```mermaid
sequenceDiagram
    participant Loop as run_render_loop
    participant R as Renderer
    participant Pipe as VideoPipeline
    participant MP as MetricsPanelModel

    Note over Loop: thread: currently main, designed<br/>to move onto its own jthread
    loop until renderer.wants_to_quit()
        Loop->>R: wait_frame()
        alt session not running (XR)
            R-->>Loop: false (sleep briefly, retry)
        else frame allowed
            R-->>Loop: true
            Loop->>Pipe: take_latest_frame()
            alt frame available
                Pipe-->>Loop: DecodedFrame
                Loop->>R: submit_video_frame(frame)
            end
            Loop->>MP: drain() (no-op today)
            Loop->>R: update_hud({metrics_panel: MP})
            Loop->>R: present_frame()
        end
    end
```

### Threading and isolation

The loop runs on the main thread today, but it is structured so it can
move onto a dedicated `std::jthread` without touching subsystems:

- The renderer is the only owner of the GL context. No other code calls
  GL functions, including the HUD canvas (which writes into a CPU buffer
  that the renderer uploads).
- The loop consumes frames through `pipeline.take_latest_frame()` and
  publishes frame traces through a `metrics::FrameTracePublisher` that
  was handed to the renderer at construction. Both endpoints are SPSC
  rings; the producer side never blocks.
- The HUD is updated with a `hud::HudState` constructed inline from the
  `MetricsPanelModel`. The model is triple-buffered and lock-free
  (see [hud.md](hud.md), [metrics.md](metrics.md)).
- `wait_frame` is the only place the loop blocks. In XR mode it blocks
  in `xrWaitFrame` (the runtime gives the loop a frame budget); in
  flat mode it processes SDL events and sleeps until the next vsync
  target.

Moving the loop to its own thread is intended to be a one-call change in
`Gargoyle::run_with_renderer`: spawn a jthread that runs the loop, join
on exit. No other changes are required because the renderer already owns
its GL context exclusively and the queues at the boundaries are
already designed for cross-thread use.

## XR backend

`XrRenderer` is pImpl'd; `<openxr/openxr.h>` and `<windows.h>` stay out
of the public header. The `Impl` struct owns:

- An `XrContext` wrapping `XrInstance` / `XrSystemId` / `XrSession`,
  the `local_space` and `view_space` reference spaces, and the set of
  enabled optional extensions (cylinder, equirect, equirect2).
- A platform GL context (`GlContextHandle`) created via
  `create_xr_gl_context` so OpenXR receives a real HDC + HGLRC, separate
  from any SDL context. The flat renderer's SDL context is not reused.
- Per-eye projection swapchains (`ViewSwapchain` per view, populated
  from `XrViewConfigurationView`).
- An `XrVideoSwapchain` for the video layer.
- An `XrHudSwapchain` for the HUD layer.
- A `hud::HudRenderer` that owns the canvas and the GL upload texture.

### Per-frame sequence

```mermaid
sequenceDiagram
    participant App as run_render_loop
    participant XR as XrRenderer
    participant Sess as XrContext
    participant Vid as XrVideoSwapchain
    participant Tex as SelectedVideoTexture
    participant Hud as HudRenderer
    participant HudSc as XrHudSwapchain
    participant Comp as OpenXR compositor

    App->>XR: wait_frame()
    XR->>Sess: poll_events()
    XR->>Sess: xrWaitFrame
    XR->>Sess: xrBeginFrame
    XR-->>App: true

    App->>XR: submit_video_frame(frame)
    XR->>XR: desired_video_layout(w,h) (sphere math)
    alt swapchain layout mismatch
        XR->>Vid: destroy + create(layout)
    end
    XR->>Vid: update(frame, padded_sphere_color)
    Vid->>Tex: update(frame) (D3D11 -> NV12 -> RGBA copy)
    Vid->>Vid: acquire image, draw_equirect_rect / draw_rect, release
    Note over XR: stamp render_begin, blt_queued

    App->>XR: update_hud(state)
    XR->>Hud: update(state, hud_config) (CPU raster + GL upload)
    XR->>HudSc: update(hud.last_pixels(), w, h) (blit into XR image)

    App->>XR: present_frame()
    XR->>Sess: xrLocateViews
    loop per view
        XR->>XR: acquire/wait/clear/release projection image
    end
    XR->>XR: build per-panel layer struct<br/>(quad / cylinder / equirect / equirect2)
    XR->>Comp: xrEndFrame(layers = [projection, video, hud])
    Note over XR: stamp render_submit, present_returned
    XR-->>App: void (publishes FrameTrace)
```

### Composition layer selection

`XrRenderer::Impl::select_layer_type` picks the layer type per panel
([xr_renderer.cc](../../src/render/xr_renderer.cc)):

```mermaid
stateDiagram-v2
    [*] --> Requested
    Requested --> Auto : layer_type == Auto
    Requested --> ForceEq2 : layer_type == Equirect2
    Requested --> ForceEq : layer_type == Equirect
    Requested --> ForceCyl : layer_type == Cylinder
    Requested --> ForceFlat : layer_type == Flat

    Auto --> Equirect2 : video panel,<br/>equirect2 supported,<br/>radius > 0.1
    Auto --> Equirect : video panel,<br/>has source FOV,<br/>equirect v1 supported
    Auto --> Cylinder : cylinder supported,<br/>radius > 0.1
    Auto --> Flat : otherwise

    ForceEq2 --> Equirect2 : if supported
    ForceEq2 --> Equirect : fallback if v1+FOV ok
    ForceEq2 --> Cylinder : fallback
    ForceEq2 --> Flat : last resort

    ForceEq --> Equirect : if supported + FOV
    ForceEq --> Cylinder : fallback
    ForceEq --> Flat : last resort

    ForceCyl --> Cylinder : if supported
    ForceCyl --> Flat : fallback

    ForceFlat --> Flat
```

The metrics HUD panel additionally collapses any spherical request into
`Auto`: HUD UI is small, head-locked, and benefits from neither
equirect2 nor equirect, so the panel ends up on a cylinder or flat
layer.

Layer builders are in [xr_layers.cc](../../src/render/xr_layers.cc):

| Builder                        | Layer type                                | Notes                                                           |
|--------------------------------|-------------------------------------------|-----------------------------------------------------------------|
| `build_quad_layer`             | `XrCompositionLayerQuad`                  | Flat rectangle, identity orientation by default.                |
| `build_cylinder_layer`         | `XrCompositionLayerCylinderKHR`           | Wraps the swapchain around a vertical-axis cylinder.            |
| `build_equirect2_layer`        | `XrCompositionLayerEquirect2KHR`          | Finite spherical patch; takes explicit horizontal+vertical FOV. |
| `build_equirect_v1_layer`      | `XrCompositionLayerEquirectKHR`           | Backing-textured fallback; needs padded swapchain.              |

The XR composition path always builds one of these per visible panel
(video, metrics) and submits them as the second/third layer after the
mandatory projection layer.

### Why a projection layer at all

`xrEndFrame` requires at least one composition layer per submitted
frame, and many runtimes refuse to composit only quad/cylinder layers
without a projection backing. `XrRenderer` always allocates per-view
swapchains and submits a projection layer that clears to a dark blue
background; the video and HUD ride on top as quad/cylinder/equirect
layers in front of it.

## Flat backend

`FlatRenderer` opens an SDL3 window with a GL 4.6 core context. It uses
the same `SelectedVideoTexture`, `VideoQuad`, and `HudRenderer` as the
XR backend; the differences are isolated to event handling and frame
presentation:

- `wait_frame` polls SDL events (quit on `SDL_EVENT_QUIT` or `Escape`,
  toggles `M` for metrics, `T` for the not-yet-implemented MAVLink
  overlay) and applies a software frame cap as a defensive fallback in
  case the GL swap returns sooner than the display refresh period.
- `present_frame` draws the video quad over the full framebuffer, then
  the HUD over it, and calls `SDL_GL_SwapWindow`.
- There is no composition layer concept; the video is always drawn as
  a fullscreen quad. The `radius`, `placement`, `pitch`/`yaw`/`roll`,
  and equirect FOV fields of `PanelConfig` are ignored.

The flat renderer is intended as a development aid: it boots in a few
hundred milliseconds without needing a headset, exercises the full
decode and HUD path, and gives a tight feedback loop for everything
except XR-specific layer behavior and controller input.

## Video texture and submit path

The `VideoTexture` concept abstracts over the GPU interop step. The
concept lives in [video_texture.h](../../src/render/interop/video_texture.h):

```cpp
template <typename T>
concept VideoTexture = requires(T t, video::DecodedFrame& frame) {
    { t.initialize() }      -> std::same_as<bool>;
    { t.update(frame) }     -> std::same_as<bool>;
    { t.lock() }            -> std::same_as<bool>;
    { t.unlock() }          -> std::same_as<void>;
    { t.texture_id() }      -> std::same_as<std::uint32_t>;
    { t.texture_target() }  -> std::same_as<std::uint32_t>;
    { t.flip_y() }          -> std::same_as<bool>;
    { t.width() }           -> std::same_as<int>;
    { t.height() }          -> std::same_as<int>;
    t.shutdown();
};
```

`SelectedVideoTexture` is chosen at compile time:

- **Windows**: `D3D11GlInteropTexture`
  ([d3d11_gl_interop_texture.h](../../src/render/interop/d3d11_gl_interop_texture.h)).
  Receives a `D3D11FrameHandle`, runs a `VideoProcessorBlt` to convert
  the FFmpeg-decoded NV12 source into an RGBA copy texture (BT.709), and
  exposes that copy through `WGL_NV_DX_interop2` as a GL texture.
  `lock`/`unlock` wrap `wglDXLockObjectsNV` / `wglDXUnlockObjectsNV`
  around the GL draw. `flip_y()` returns `true` because the D3D11
  texture origin is top-left, while GL samples bottom-left.

- **Linux**: `DmaBufEglTexture`
  ([dmabuf_egl_texture.h](../../src/render/interop/dmabuf_egl_texture.h)).
  Receives a `VaapiFrameHandle`, exports the surface as a DMA-BUF, imports
  it into EGL as `EGL_LINUX_DMA_BUF_EXT`, and binds it via
  `glEGLImageTargetTexture2DOES`. `lock`/`unlock` are no-ops; `flip_y()`
  returns `false`. (Written but never compiled or run; see status.)

- **Android (intent)**: `AHardwareBufferEglTexture` over
  `GL_TEXTURE_EXTERNAL_OES`. Not implemented; see
  [platform_android.md](platform_android.md).

### Per-frame submit sequence

```mermaid
sequenceDiagram
    participant XR as XrRenderer / FlatRenderer
    participant SC as XrVideoSwapchain<br/>(XR only)
    participant Tex as SelectedVideoTexture
    participant Quad as VideoQuad
    participant GPU as GL / driver

    XR->>Tex: update(DecodedFrame)
    Note over Tex: D3D11: VideoProcessorBlt NV12->RGBA<br/>then wglDXRegister on first call
    Tex-->>XR: ok

    alt XR
        XR->>SC: update(frame, clear_color)
        SC->>SC: xrAcquireSwapchainImage + Wait
        SC->>SC: glBindFramebuffer(image FBO)
        SC->>Tex: lock()
        SC->>Quad: draw_equirect_rect(...) or draw_rect(...)
        Quad->>GPU: glDrawArrays
        SC->>Tex: unlock()
        SC->>SC: xrReleaseSwapchainImage
    else Flat
        XR->>Tex: lock()
        XR->>Quad: draw(target, id, w, h, video_w, video_h, flip_y)
        Quad->>GPU: glDrawArrays
        XR->>Tex: unlock()
    end
```

`VideoQuad` is a small VAO+VBO+shader bundle with three entry points:

- `draw` and `draw_rect` are vanilla textured-quad blits with
  aspect-preserving letterboxing.
- `draw_equirect_rect` is used when the panel is on an equirect (v1) layer.
  The shader maps the source rectangle into a backing texture whose
  full 2pi/pi extent contains the patch at the center, leaving the rest
  transparent. The backing texture size and source rect offset come from
  `equirect_backing_for_patch` (see "Geometric algebra" below).

The equirect2 path does not draw an explicit backing: the runtime applies
the finite-patch angles directly, so `XrVideoSwapchain` updates the
source texture without any padding and the renderer hands it through
`build_equirect2_layer`.

## HUD swapchain

The XR backend keeps the HUD on its own composition layer rather than
drawing it into each per-eye projection. The advantages are runtime
sampling (HUD text stays crisp regardless of headset resolution) and
zero per-eye work for the HUD itself.

`XrHudSwapchain` ([xr_hud_swapchain.h](../../src/render/xr_hud_swapchain.h))
owns:

- An `XrSwapchain` sized to the HUD canvas (default 1024x512).
- One GL FBO per swapchain image.
- A source `GL_TEXTURE_2D` that the HUD canvas pixels are uploaded into
  via `glTexSubImage2D`.
- A blit shader that draws the source texture into the acquired
  framebuffer.

Per frame, `update(pixels, w, h)` acquires the next image, uploads, blits,
and releases. The renderer then references the swapchain handle in the
appropriate composition-layer struct (`XrCompositionLayerQuad` for the
typical head-locked HUD) and submits it in `xrEndFrame`.

## Geometric algebra

The render module uses Geometric Algebra (the 3D Euclidean algebra G3
plus a sphere expressed as a dual sphere in the conformal model) for
the math that maps the rectangular source video onto a portion of a
sphere around the viewer. The implementation lives in
[ga_geometry.h](../../src/render/ga_geometry.h) and
[ga_geometry.cc](../../src/render/ga_geometry.cc).

### Why GA

The data structures the algebra produces are the same things OpenXR
already wants: an `XrPosef` (orientation + position) and a `radius`. The
algebra just keeps the construction explicit:

- A rotor `Rotor3` in the even subalgebra G3+ is built from a
  pitch/yaw/roll triple, then converted to an `XrQuaternionf` at the
  boundary.
- The viewing sphere is constructed as the conformal dual sphere
  `sigma = c - 1/2 r^2 e_inf`. Only the center `c` and radius `r` cross
  into OpenXR, but the construction makes the "this is a sphere, the
  pose is the sphere's center" relationship explicit. (For
  `XR_KHR_composition_layer_equirect2`, OpenXR's `pose.position` is in
  fact the center of the sphere, not a tangent point on its surface.)
- The source video's rectilinear FOV is converted into an
  `AngularExtent` (horizontal + vertical half-angles) and the
  bounding planes of the frustum are kept as bivectors `Bivector3`
  produced by the wedge of normalized edge rays with `up` / `right`.
  Those bivectors are not used yet in the live render path; they are
  the seed for a future projection that maps source UVs onto the
  spherical patch.

The bridge between GA and OpenXR is one helper line in
[ga_geometry.h](../../src/render/ga_geometry.h):

```cpp
[[nodiscard]] XrQuaternionf to_quaternion() const noexcept {
    return XrQuaternionf{-b23, -b31, -b12, s};
}
```

The sign flips reflect that GA rotors and quaternions act on vectors
with the opposite "side" convention (`R v reverse(R)` vs `q v q*`).

### Why it does not work correctly yet

The current sampling step in `VideoQuad::draw_equirect_rect` treats the
source rectangle as a finite equirectangular patch and writes it into a
backing texture, then OpenXR maps that backing onto the cylindrical or
spherical layer. The result resembles a cylinder (constant vertical
extent per longitude) rather than a true sphere (vertical extent
narrowing toward the poles by `cos(lambda)`).

The pieces in place that the corrected version will use:

- `sphere_direction_from_equirect(longitude, latitude)` computes the unit
  direction on the sphere.
- `rectilinear_uv_from_sphere_direction(direction, extent)` computes the
  source UV that should appear at that direction. This is the inverse of
  what `draw_equirect_rect` does today.
- `equirect_backing_for_patch(...)` sizes the backing texture for the
  equirect v1 fallback so that the source rectangle occupies the
  fraction `H / 2pi` x `V / pi` of the backing, with the rest cleared to
  `padded_sphere_color`.

The intended correction is to drive the v1 fallback's backing texture
sampler from the inverse map (rectilinear -> sphere), so a row at the
top of the source becomes a curved arc on the sphere rather than a
straight band on the cylinder. The equirect2 path inherits the same
behavior because it sees the same backing layout in source pixels (just
without the transparent padding).

This is a known-broken visual bug; the math machinery to fix it is
already in `ga_geometry.cc`, but the integration into the shader (or
into a more correctly authored backing texture) is not done.

## Cross-references

- Frame source side of the submit path: [video_pipeline.md](video_pipeline.md).
- HUD canvas, panel layout, and HUD swapchain consumer:
  [hud.md](hud.md).
- Trace timestamps captured by the renderer and consumed by metrics:
  [metrics.md](metrics.md), section "Frame latency aggregator".
- Android-specific notes (`AHardwareBuffer`, `GL_TEXTURE_EXTERNAL_OES`):
  [platform_android.md](platform_android.md).
