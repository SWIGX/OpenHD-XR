# HUD

The HUD subsystem rasterizes per-frame overlays into a CPU pixel buffer,
uploads that buffer to a GL texture, and lets the renderer composite it
on top of the video. It is intentionally renderer-agnostic: HUD code
never calls GL or OpenXR directly except through the `HudRenderer`
wrapper, and that wrapper is the same on both XR and flat backends.

Today the HUD has one live panel (`MetricsPanel`) plus the layout slots
and visibility flag for future MAVLink-driven panels.

## Scope

| In scope                                                          | Out of scope                                                |
|-------------------------------------------------------------------|-------------------------------------------------------------|
| Canvas, panel concept, ASCII font rasterizer                      | True 3D widgets (rendered with proper geometry)             |
| Metrics panel (text + sparklines + bottleneck bar)                | MAVLink panels (artificial horizon, battery, GPS, ...)      |
| HUD placement: head-locked vs world-locked composition            | In-VR settings menu (planned but not implemented)           |
| Lock-free hand-off from metrics scheduler to render thread        | Localized text, font fallback, RTL layout                   |

## Status

- The only implemented panel is `MetricsPanel`. Its consumers are the
  scheduler thread (filling a `UIMetricsBuffer`) and the render thread
  (drawing the buffer onto the canvas).
- `HudConfig::mavlink_visible` exists, but there is no MAVLink panel; the
  flag is toggleable from `FlatRenderer` (`T` key) and observed by the XR
  renderer as a placeholder branch.
- The canvas font is a small built-in 5x7 ASCII bitmap. No vector text,
  no Unicode, no kerning.
- Head-locked vs world-locked placement is honored on the XR backend
  only. The flat backend always draws the HUD in the top-left of the
  window.
- The XR backend selects the HUD layer type (flat / cylinder / equirect
  fallback) using the same logic as the video panel, with equirect
  variants collapsed to `Auto` because the HUD never has a source FOV.

## Components

```mermaid
classDiagram
    class HudConfig {
        +PanelConfig metrics
        +PanelConfig video
        +bool mavlink_visible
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
    class HudState {
        +MetricsPanelModel* metrics_panel
        +(future) mavlink::Telemetry*
    }
    class HudRenderer {
        +initialize(w,h) bool
        +update(HudState, HudConfig) void
        +draw(viewport_w, viewport_h) void
        +last_pixels() span~uint8~
        +canvas_width() int
        +canvas_height() int
        +visible() bool
        +shutdown() void
    }
    class Canvas {
        +reset(w, h) bool
        +pixels() span~uint8~
        +clear() void
        +fill_rect(Rect, Rgba) void
        +draw_text(Point, sv, Rgba, scale) void
    }
    class HudPanel~P~ {
        <<concept>>
        +render(Canvas&, PanelRegion, HudState) void
    }
    class MetricsPanel {
        +render(Canvas&, PanelRegion, HudState) void
        +build_lines(HudState) vector~string~
    }
    class MetricsPanelModel {
        +publish_buffer(UIMetricsBuffer) void
        +acquire_latest() UIMetricsBuffer*
    }
    class UIMetricsBuffer {
        +video_lines, net_lines, stage_lines
        +latency_history_ms, net_history_kbps
        +Snapshot snapshot
        +bool is_valid
    }

    MetricsPanel ..|> HudPanel
    HudRenderer *-- Canvas
    HudRenderer *-- MetricsPanel
    HudRenderer ..> HudState : reads
    HudRenderer ..> HudConfig : reads
    HudState ..> MetricsPanelModel : pointer
    MetricsPanelModel ..> UIMetricsBuffer : triple-buffered
    HudConfig *-- PanelConfig
```

## Per-frame flow

```mermaid
sequenceDiagram
    participant Loop as run_render_loop (render thread)
    participant MP as MetricsPanelModel
    participant State as HudState
    participant R as Renderer
    participant Hud as HudRenderer
    participant Canvas as Canvas
    participant Panel as MetricsPanel
    participant Sched as Scheduler thread

    Note over Sched: 8 ms cadence
    Sched->>MP: publish_buffer(UIMetricsBuffer)

    Note over Loop: per render frame
    Loop->>MP: drain() (no-op today)
    Loop->>State: build HudState { metrics_panel: &MP }
    Loop->>R: update_hud(state)
    R->>Hud: update(state, config)
    Hud->>Canvas: clear()
    alt config.metrics.visible
        Hud->>Panel: render(canvas, region, state)
        Panel->>MP: acquire_latest() -> UIMetricsBuffer*
        Panel->>Canvas: fill_rect, draw_text, fill_rect (graphs)
    end
    Hud->>Hud: upload_to_gl() if canvas changed
    Loop->>R: present_frame()
    Note over R: XR: blit canvas -> XrHudSwapchain image,<br/>build composition layer for HUD<br/>Flat: HudRenderer.draw() over window
```

## HudRenderer

`HudRenderer` ([hud_renderer.h](../../src/hud/hud_renderer.h)) owns the
single `Canvas` and the GL resources needed to upload and draw it:

- A 1024x512 RGBA8 `Canvas` (default size; configurable via
  `initialize(w, h)`).
- A `GL_TEXTURE_2D` initialized once via `glTexImage2D` and refreshed via
  `glTexSubImage2D` only when the canvas content has changed
  (`canvas_revision_` vs `uploaded_revision_`).
- A small shader program + VAO + VBO that draws a textured quad of the
  canvas into the current framebuffer (only used by `FlatRenderer`; the
  XR backend reads `last_pixels()` and uploads it into a separate
  `XrHudSwapchain` instead).
- Held panel instances; today only `MetricsPanel`.

`update(state, config)`:

1. Calls `run_panels(state, config)`, which clears the canvas and asks
   each enabled panel to draw into a layout region.
2. Bumps `canvas_revision_` if any panel rendered.
3. Calls `upload_to_gl()` to push the new pixels into the GL texture.

`draw(viewport_w, viewport_h)`:

- Used by `FlatRenderer` only.
- Blits the canvas as a top-left aligned, aspect-preserving textured
  quad with a 12-pixel margin.
- Saves and restores the GL `CULL_FACE`/`DEPTH_TEST`/`BLEND` enable
  state and the `BlendFunc` it set.

`last_pixels()` exposes the canvas's raw pixel span so the XR backend's
`XrHudSwapchain::update` can upload the same buffer into the XR
swapchain image. The render thread is the only thread that touches
canvas pixels or GL state.

## Canvas

`Canvas` ([canvas.h](../../src/hud/canvas.h), [canvas.cc](../../src/hud/canvas.cc))
is a CPU pixel buffer with a tiny drawing API:

- `clear()`, `fill_rect(Rect, Rgba)`, `draw_text(Point, sv, Rgba, scale)`.
- RGBA8 row-major, origin at the top-left.
- ASCII-only 5x7 bitmap glyph atlas, drawn at integer pixel scales.

The canvas is renderer-agnostic. Panels never see the underlying
texture; they receive the canvas and a region by reference.

## HudPanel concept

```cpp
template <class P>
concept HudPanel = requires(P p, Canvas& canvas, PanelRegion const& region,
                            HudState const& state) {
    { p.render(canvas, region, state) } noexcept -> std::same_as<void>;
};
```

A panel is a value type that knows how to draw into a `PanelRegion` of
the canvas given the current `HudState`. The constraint is checked via
`static_assert(HudPanel<MetricsPanel>)` at the bottom of
[metrics_panel.h](../../src/hud/metrics_panel.h).

`HudState` is constructed once per frame by the application
([render_loop.h](../../src/app/render_loop.h)):

```cpp
hud::HudState hud_state{
    .metrics_panel = &metrics_panel,
};
renderer.update_hud(hud_state);
```

When MAVLink panels land, the natural extension is one additional field
per data source:

```cpp
// hud/hud_state.h (future)
struct HudState {
    MetricsPanelModel const* metrics_panel = nullptr;
    mavlink::TelemetryModel const* mavlink = nullptr;
};
```

`HudRenderer::run_panels` then asks each enabled panel for its region
and dispatches. Panels never own the data; they read pointers handed in
through `HudState`.

## Metrics panel

`MetricsPanel` ([metrics_panel.h](../../src/hud/metrics_panel.h),
[metrics_panel.cc](../../src/hud/metrics_panel.cc)) is the only fully
implemented panel.

It reads from a `metrics::UIMetricsBuffer` through `MetricsPanelModel`'s
triple-buffered `acquire_latest()` (see [metrics.md](metrics.md), section
"UI buffer publication"). Both `MetricsPanelModel::acquire_latest` and
`UIMetricsBuffer` itself are designed to be touched on the render
thread without any synchronization: the index swap that promotes a new
buffer to "ready" happens on the scheduler thread, and the renderer
only sees a stable pointer for the duration of one frame.

Layout (1024x512 canvas, 145 px tall panel centered vertically):

```mermaid
flowchart TB
    subgraph Panel["Metrics panel (1024 x 145)"]
        subgraph Col1["Column 1: VIDEO PERFORMANCE"]
            v1["video_line1 (FPS / decoded / overwrites)"]
            v2["video_line2 (submit accepted / drops)"]
            v3["video_line3 (latency mean / p95 / p99)"]
            g1["Latency sparkline + max marker"]
        end
        subgraph Col2["Column 2: NETWORKS & LINKS"]
            n1["net_line1 (Kbps / pkt/s)"]
            n2["net_line2 (RTP gaps / drops)"]
            n3["net_line3 (MAVLink Kbps / pkts / errors)"]
            g2["Network Kbps sparkline + peak marker"]
        end
        subgraph Col3["Column 3: PIPELINE DELAYS"]
            s1["stage_line1 (NET: rx -> dep -> sub)"]
            s2["stage_line2 (DEC: queue -> dec -> out)"]
            s3["stage_line3 (REN: queue / blt / cmp / vr | gpu)"]
            g3["NET / DEC / REN stacked bottleneck bar"]
        end
    end
```

The buffer is split deliberately: text and sparkline arrays are
pre-formatted on the scheduler thread (heavier work: snprintf,
percentile reads, network history shift), so the render thread only
does paste-and-rectangle operations. With the panel rendering at
90-120 Hz and the scheduler republishing the buffer every 8 ms (~120
Hz), the panel always sees a fresh enough buffer; if the renderer
overruns the scheduler, the previous buffer just stays visible for one
or two extra frames.

## HUD placement (XR)

`PanelConfig::placement` decides which OpenXR reference space the layer
is anchored to:

- `HeadLocked` -> `xr.view_space()`. The layer follows the headset's
  view pose, so the panel stays in front of the user's gaze.
- `WorldLocked` -> `xr.local_space()`. The layer is fixed in the user's
  local tracking space, so they can turn away from it.

`pitch` / `yaw` / `roll` and `x_offset` / `y_offset` then translate /
rotate the layer within that space. The orientation is built via the
geometric algebra rotor in [ga_geometry.cc](../../src/render/ga_geometry.cc)
and converted to an `XrQuaternionf` at the boundary; see
[render.md](render.md) for the math.

For the metrics panel the defaults
([config.h](../../src/app/config.h)) put it head-locked, slightly below
the gaze and tilted up so it reads naturally:

```
placement = HeadLocked
y_offset  = -0.45
pitch     = -20 degrees
depth     = 1.0 m
scale     = 1.0
```

For the video panel the defaults are world-locked, larger, in front of
the user, with a 2 m sphere radius for the equirect/cylinder fallback:

```
placement = WorldLocked
depth     = 3.0 m
scale     = 1.5
radius    = 2.0 m
source_horizontal_fov_deg = 90
layer_type = Auto
```

Both panels can be overridden via the TOML `[hud.metrics]` and
`[video.xr]` sections.

## HUD on the XR backend

```mermaid
sequenceDiagram
    participant XR as XrRenderer
    participant Hud as HudRenderer
    participant Up as XrHudSwapchain
    participant Comp as OpenXR compositor

    XR->>Hud: update(state, config)
    Note over Hud: rasterize panels onto Canvas<br/>+ glTexSubImage2D upload to source texture
    XR->>Hud: last_pixels(), canvas_width(), canvas_height()
    XR->>Up: update(pixels, w, h)
    Up->>Up: xrAcquire/Wait/Blit/Release into XR image
    XR->>XR: build XrCompositionLayerQuad/Cylinder/...<br/>using PanelConfig (head_space vs local_space)
    XR->>Comp: xrEndFrame(layers = [projection, video, hud])
```

The HUD ends up as a separate composition layer rather than baked into
the per-eye projection. Two advantages:

- Text is sampled at the compositor's native rate, so it stays sharp
  regardless of headset resolution / per-eye rendering size.
- Per-eye projection work is constant in the HUD canvas size (zero, in
  fact: the HUD doesn't write to the projection swapchain at all).

## HUD on the flat backend

`FlatRenderer::present_frame` calls `hud_.draw(viewport_w, viewport_h)`
after the video quad. The HUD renders into the same default framebuffer
the SDL window owns, blended on top of the video.

The flat backend ignores all spatial fields of `PanelConfig` (placement,
pitch/yaw/roll, depth, scale): the HUD is always rendered top-left at a
fixed margin. This makes flatmode useful for iterating on canvas/panel
content without dealing with VR placement.

The flat backend also wires two debug toggles on the SDL window:

- `M`: toggles `hud_config_.metrics.visible`.
- `T`: toggles `hud_config_.mavlink_visible` (placeholder).

## Adding a new panel

`MetricsPanel` is a static-method-only type; future panels can mirror
that shape or be value types with state. The general pattern:

1. Define the data model:
   - For data that arrives on a background thread (MAVLink parser),
     follow the `MetricsPanelModel` pattern: triple-buffered
     `UIBuffer`, publisher on the producer thread, lock-free
     `acquire_latest()` on the render thread.
   - For data already pulled per-frame from elsewhere (e.g. an enum
     state), pass it directly through `HudState`.
2. Add a field to `HudState` pointing to the model (`mavlink_telemetry`,
   etc.).
3. Write a panel type satisfying the `HudPanel` concept. Its `render`
   method does:
   - Optionally call `model.acquire_latest()` and bail if the buffer is
     not valid.
   - Use `Canvas::fill_rect` / `draw_text` to paint into its region.
4. Hold the panel instance in `HudRenderer` (today `MetricsPanel
   metrics_panel_`).
5. In `HudRenderer::run_panels`, assign the panel a `PanelRegion`
   inside the canvas and call its `render`. Panels coexist on the same
   canvas; the layout strategy is up to the renderer.
6. Add visibility configuration: either reuse `HudConfig::mavlink_visible`
   for the whole MAVLink overlay (current shape), or split it into
   sub-flags per widget (`battery_visible`, `horizon_visible`, ...) once
   the widget set grows.

## Intended MAVLink panels

The legacy plan describes an artificial horizon, altitude/speed tapes,
battery, GPS, and RSSI widgets. The HUD layer is structured to make
these additive:

```mermaid
flowchart LR
    subgraph Producer["MAVLink RX thread (planned)"]
        Parse["mavlink_parse_char<br/>(ATTITUDE, VFR_HUD, GPS_RAW_INT,<br/>BATTERY_STATUS, RC_CHANNELS,<br/>SYS_STATUS, RADIO_STATUS)"]
        Model["mavlink::TelemetryModel<br/>(triple-buffered)"]
    end

    subgraph Render["Render thread"]
        State["HudState{ ..., mavlink: &TelemetryModel }"]
        Horizon["ArtificialHorizonPanel"]
        Battery["BatteryPanel"]
        Gps["GpsPanel"]
        Rssi["RssiPanel"]
    end

    Parse --> Model
    Model -. acquire_latest .-> State
    State --> Horizon
    State --> Battery
    State --> Gps
    State --> Rssi
```

The canvas API as it stands is enough for ASCII-style text and
rectangle widgets (battery bar, RSSI bars, simple coloured GPS pip).
A widget like the artificial horizon needs either an extension to
`Canvas` (line rasterizer, rotated text) or a dedicated GL pass that
draws geometry directly into the HUD framebuffer before
`HudRenderer::draw` paints the canvas overlay; both are open design
choices.

For widgets that need to be world-positioned at scale (e.g. a 1:1
horizon line that aligns with the real horizon as seen through the
video), the natural fit is a separate composition layer rather than a
canvas panel. The XR backend already builds one composition layer per
visible HUD panel, so the same code path extends to a "horizon" layer
that uses its own swapchain. That is a larger change but does not
disrupt the current canvas-based HUD.

## Cross-references

- Data source for `MetricsPanel`: [metrics.md](metrics.md), sections
  "UI buffer publication" and "What gets shown vs what gets logged".
- How the XR backend renders the HUD as a composition layer:
  [render.md](render.md), section "HUD swapchain".
- Configuration of `PanelConfig` fields: [README.md](README.md),
  section "Configuration".
