#include "render/xr_renderer.h"

#include <glad/gl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <thread>
#include <vector>

#include "base/cache_isolated_atomic.h"
#include "base/check.h"
#include "base/clock.h"
#include "base/log.h"
#include "hud/hud_renderer.h"
#include "render/gl_context.h"
#include "render/xr_check.h"
#include "render/xr_context.h"
#include "render/xr_hud_swapchain.h"
#include "render/xr_layers.h"
#include "render/xr_video_swapchain.h"

namespace gargoyle::render {

namespace {
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kMinCurvedRadius = 0.1f;
constexpr XrCompositionLayerFlags kAlphaBlendFlags =
    XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;

// xrGetOpenGLGraphicsRequirementsKHR is part of XR_KHR_opengl_enable - an
// extension function, so it must be resolved via xrGetInstanceProcAddr
// rather than linked directly.
bool load_get_gl_requirements(XrInstance instance, PFN_xrGetOpenGLGraphicsRequirementsKHR& out) {
  XR_CHECK(instance,
           xrGetInstanceProcAddr(
               instance, "xrGetOpenGLGraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&out)));
  return true;
}

}  // namespace

struct XrRenderer::Impl {
  Impl(metrics::FrameTracePublisher publisher, hud::HudConfig initial_hud) noexcept
      : hud_config{initial_hud},
        frame_traces{publisher} {}

  struct ViewSwapchain {
    XrSwapchain handle = XR_NULL_HANDLE;
    int32_t width = 0;
    int32_t height = 0;
    std::vector<XrSwapchainImageOpenGLKHR> images;
    std::vector<uint32_t> fbos;  // one GL FBO per image, attaches images[i].image
  };

  XrContext xr;
  GlContextPtr gl{nullptr, &destroy_gl_context};
  XrGraphicsBindingGl gl_binding{};
  std::vector<XrViewConfigurationView> view_configs;
  std::vector<ViewSwapchain> swapchains;
  std::vector<XrView> frame_views;
  std::vector<XrCompositionLayerProjectionView> frame_proj_views;
  XrVideoSwapchain video_swapchain;
  XrHudSwapchain hud_swapchain;
  hud::HudRenderer hud_renderer;
  hud::HudConfig hud_config;

  // Cache-line isolated render-thread counters sampled by snapshot().
  struct Counters {
    base::CacheIsolatedAtomicU64 frames_submitted;
    base::CacheIsolatedAtomicU64 frames_presented;
    base::CacheIsolatedAtomicU64 texture_update_failures;
    base::CacheIsolatedAtomicU64 present_calls;
  };

  Counters counters;
  metrics::FrameTracePublisher frame_traces;
  bool hud_renderer_ready = false;
  bool hud_swapchain_ready = false;
  bool hud_ready_to_submit = false;
  video::FrameTrace latest_presented{};
  bool video_swapchain_created = false;
  bool video_ready = false;
  bool sample_pending = false;
  XrViewConfigurationType view_type = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  int64_t color_format = 0;
  bool quit_requested = false;
  bool frame_begun = false;
  XrFrameState frame_state{XR_TYPE_FRAME_STATE};

  enum class LayerType {
    None,
    Equirect2,
    Equirect,
    Cylinder,
    Flat
  };
  LayerType last_video_layer_type = LayerType::None;
  LayerType last_hud_layer_type = LayerType::None;

  [[nodiscard]] LayerType select_layer_type(std::string_view panel_name, hud::PanelConfig const& cfg) const noexcept {
    hud::PanelLayerType requested = cfg.layer_type;
    bool const is_metrics = (panel_name == "metrics");
    if (is_metrics) {
      if (requested == hud::PanelLayerType::Equirect || requested == hud::PanelLayerType::Equirect2) {
        requested = hud::PanelLayerType::Auto;
      }
    }

    bool const has_source_fov = cfg.source_horizontal_fov_deg > 0.0f;

    if (requested == hud::PanelLayerType::Auto) {
      if (!is_metrics && xr.equirect_v2_supported() && cfg.radius > kMinCurvedRadius) {
        return LayerType::Equirect2;
      }
      if (!is_metrics && has_source_fov && xr.equirect_v1_supported() && cfg.radius > kMinCurvedRadius) {
        return LayerType::Equirect;
      }
      if (xr.cylinder_supported() && cfg.radius > kMinCurvedRadius) {
        return LayerType::Cylinder;
      }
      return LayerType::Flat;
    }

    if (requested == hud::PanelLayerType::Equirect2) {
      if (xr.equirect_v2_supported()) {
        return LayerType::Equirect2;
      }
      if (has_source_fov && xr.equirect_v1_supported()) {
        return LayerType::Equirect;
      }
      if (xr.cylinder_supported()) {
        return LayerType::Cylinder;
      }
      return LayerType::Flat;
    }

    if (requested == hud::PanelLayerType::Equirect) {
      if (has_source_fov && xr.equirect_v1_supported()) {
        return LayerType::Equirect;
      }
      if (xr.cylinder_supported()) {
        return LayerType::Cylinder;
      }
      return LayerType::Flat;
    }

    if (requested == hud::PanelLayerType::Cylinder) {
      if (xr.cylinder_supported()) {
        return LayerType::Cylinder;
      }
      return LayerType::Flat;
    }

    return LayerType::Flat;
  }

  XrVideoSwapchainLayout desired_video_layout(int frame_width, int frame_height) const noexcept {
    XrVideoSwapchainLayout layout{
        .source_width = frame_width,
        .source_height = frame_height,
        .output_width = frame_width,
        .output_height = frame_height,
        .source_rect_x = 0,
        .source_rect_y = 0,
        .source_rect_width = frame_width,
        .source_rect_height = frame_height,
    };

    hud::PanelConfig const& cfg = hud_config.video;
    LayerType const selected_type = select_layer_type("video", cfg);
    if ((selected_type != LayerType::Equirect2 && selected_type != LayerType::Equirect) ||
        cfg.source_horizontal_fov_deg <= 0.0f || frame_width <= 0 || frame_height <= 0) {
      return layout;
    }

    float const panel_radius = cfg.radius > kMinCurvedRadius ? cfg.radius : cfg.depth;
    float const source_aspect = static_cast<float>(frame_width) / static_cast<float>(frame_height);
    SphericalPanelGeometry const geometry = render::spherical_panel_geometry(
        Vec3{.x = cfg.x_offset, .y = cfg.y_offset, .z = 0.0f},
        panel_radius,
        cfg.pitch,
        cfg.yaw,
        cfg.roll,
        3.2f * cfg.scale,
        source_aspect,
        cfg.source_horizontal_fov_deg,
        cfg.source_vertical_fov_deg);
    AngularExtent const extent = geometry.visible_extent;
    layout.source_horizontal_fov = extent.horizontal;
    layout.source_vertical_fov = extent.vertical;

    if (selected_type == LayerType::Equirect2) {
      return layout;
    }

    EquirectBackingLayout const backing = render::equirect_backing_for_patch(
        frame_width, frame_height, extent, xr.max_swapchain_image_width(), xr.max_swapchain_image_height());
    layout.output_width = backing.width;
    layout.output_height = backing.height;
    layout.source_rect_x = backing.source_rect.x;
    layout.source_rect_y = backing.source_rect.y;
    layout.source_rect_width = backing.source_rect.width;
    layout.source_rect_height = backing.source_rect.height;
    return layout;
  }

  bool query_gl_requirements(XrGraphicsRequirementsOpenGLKHR& out) {
    PFN_xrGetOpenGLGraphicsRequirementsKHR fn = nullptr;
    if (!load_get_gl_requirements(xr.instance(), fn))
      return false;
    XR_CHECK(xr.instance(), fn(xr.instance(), xr.system(), &out));
    GG_DEBUG("OpenXR GL requirements: min {}.{}, max {}.{}",
             XR_VERSION_MAJOR(out.minApiVersionSupported),
             XR_VERSION_MINOR(out.minApiVersionSupported),
             XR_VERSION_MAJOR(out.maxApiVersionSupported),
             XR_VERSION_MINOR(out.maxApiVersionSupported));
    return true;
  }

  bool enumerate_views() {
    uint32_t count = 0;
    XR_CHECK(xr.instance(),
             xrEnumerateViewConfigurationViews(xr.instance(), xr.system(), view_type, 0, &count, nullptr));
    GG_CHECK(count > 0, "runtime reported zero view configuration views");

    view_configs.assign(count, XrViewConfigurationView{XR_TYPE_VIEW_CONFIGURATION_VIEW});
    XR_CHECK(
        xr.instance(),
        xrEnumerateViewConfigurationViews(xr.instance(), xr.system(), view_type, count, &count, view_configs.data()));
    return true;
  }

  bool pick_color_format() {
    uint32_t fmt_count = 0;
    XR_CHECK(xr.instance(), xrEnumerateSwapchainFormats(xr.session(), 0, &fmt_count, nullptr));
    GG_CHECK(fmt_count > 0, "runtime reported zero swapchain formats");

    std::vector<int64_t> formats(fmt_count);
    XR_CHECK(xr.instance(), xrEnumerateSwapchainFormats(xr.session(), fmt_count, &fmt_count, formats.data()));

    auto pick = [&](int64_t wanted) { return std::ranges::find(formats, wanted) != formats.end(); };
    if (pick(GL_SRGB8_ALPHA8))
      color_format = GL_SRGB8_ALPHA8;
    else if (pick(GL_RGBA8))
      color_format = GL_RGBA8;
    else
      color_format = formats.front();
    return true;
  }

  bool create_swapchains() {
    swapchains.resize(view_configs.size());
    for (size_t i = 0; i < view_configs.size(); ++i) {
      auto const& vc = view_configs[i];
      auto& sc = swapchains[i];
      sc.width = static_cast<int32_t>(vc.recommendedImageRectWidth);
      sc.height = static_cast<int32_t>(vc.recommendedImageRectHeight);

      XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
      ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
      ci.format = color_format;
      ci.sampleCount = 1;
      ci.width = vc.recommendedImageRectWidth;
      ci.height = vc.recommendedImageRectHeight;
      ci.faceCount = 1;
      ci.arraySize = 1;
      ci.mipCount = 1;
      XR_CHECK(xr.instance(), xrCreateSwapchain(xr.session(), &ci, &sc.handle));

      uint32_t img_count = 0;
      XR_CHECK(xr.instance(), xrEnumerateSwapchainImages(sc.handle, 0, &img_count, nullptr));
      GG_CHECK(img_count > 0, "swapchain {} reported zero images", i);
      sc.images.assign(img_count, XrSwapchainImageOpenGLKHR{XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR});
      XR_CHECK(xr.instance(),
               xrEnumerateSwapchainImages(
                   sc.handle, img_count, &img_count, reinterpret_cast<XrSwapchainImageBaseHeader*>(sc.images.data())));

      sc.fbos.resize(img_count, 0);
      glGenFramebuffers(static_cast<GLsizei>(img_count), sc.fbos.data());
      for (uint32_t j = 0; j < img_count; ++j) {
        glBindFramebuffer(GL_FRAMEBUFFER, sc.fbos[j]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sc.images[j].image, 0);
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
          GG_ERROR("FBO incomplete for view {} image {} (0x{:x})", i, j, status);
          return false;
        }
      }
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    return true;
  }

  bool initialize() {
    if (!xr.create_instance())
      return false;
    if (!xr.select_system())
      return false;

    XrGraphicsRequirementsOpenGLKHR gl_req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
    if (!query_gl_requirements(gl_req))
      return false;

    XrGlRequirements req{
        .min_api_version = gl_req.minApiVersionSupported,
        .max_api_version = gl_req.maxApiVersionSupported,
    };
    gl = create_xr_gl_context(req, gl_binding);
    if (!gl) {
      GG_ERROR("create_xr_gl_context failed");
      return false;
    }

    if (!xr.create_session(gl_binding))
      return false;
    if (!enumerate_views())
      return false;
    if (!pick_color_format())
      return false;
    if (!create_swapchains())
      return false;
    frame_views.resize(swapchains.size(), XrView{XR_TYPE_VIEW});
    frame_proj_views.resize(swapchains.size(),
                            XrCompositionLayerProjectionView{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});

    GG_INFO("XrRenderer initialized: {} views, {}x{} each, format 0x{:x}",
            swapchains.size(),
            swapchains.empty() ? 0 : swapchains[0].width,
            swapchains.empty() ? 0 : swapchains[0].height,
            color_format);
    return true;
  }

  void update_hud(hud::HudState const& state) noexcept {
    if (!hud_renderer_ready) {
      if (!hud_renderer.initialize()) {
        GG_ERROR("xr_renderer: HUD renderer init failed");
        return;
      }
      hud_renderer_ready = true;
    }
    hud_renderer.update(state, hud_config);
    if (!hud_renderer.visible()) {
      hud_ready_to_submit = false;
      return;
    }
    if (!hud_swapchain_ready) {
      if (!hud_swapchain.create(
              xr.instance(), xr.session(), color_format, hud_renderer.canvas_width(), hud_renderer.canvas_height())) {
        GG_ERROR("xr_renderer: HUD swapchain create failed");
        return;
      }
      hud_swapchain_ready = true;
    }
    auto const& pixels = hud_renderer.last_pixels();
    if (!hud_swapchain.update(pixels, hud_renderer.canvas_width(), hud_renderer.canvas_height())) {
      hud_ready_to_submit = false;
      return;
    }
    hud_ready_to_submit = true;
  }

  bool wait_frame() {
    if (!xr.poll_events()) {
      quit_requested = true;
      sample_pending = false;
      return false;
    }
    if (!xr.running()) {
      sample_pending = false;
      std::this_thread::sleep_for(std::chrono::milliseconds{5});
      return false;
    }

    XrFrameWaitInfo wait_info{XR_TYPE_FRAME_WAIT_INFO};
    frame_state = XrFrameState{XR_TYPE_FRAME_STATE};
    if (auto r = xrWaitFrame(xr.session(), &wait_info, &frame_state); XR_FAILED(r)) {
      char buf[XR_MAX_RESULT_STRING_SIZE]{};
      GG_ERROR("xrWaitFrame failed: {}", xr_result_str(xr.instance(), r, buf));
      quit_requested = true;
      sample_pending = false;
      return false;
    }

    XrFrameBeginInfo begin_info{XR_TYPE_FRAME_BEGIN_INFO};
    if (auto r = xrBeginFrame(xr.session(), &begin_info); XR_FAILED(r)) {
      char buf[XR_MAX_RESULT_STRING_SIZE]{};
      GG_ERROR("xrBeginFrame failed: {}", xr_result_str(xr.instance(), r, buf));
      quit_requested = true;
      sample_pending = false;
      return false;
    }
    frame_begun = true;
    return true;
  }

  void submit_video_frame(video::DecodedFrame& frame) {
    latest_presented.stamps = frame.stamps;
    latest_presented.stamps.render_begin = base::now();
    XrVideoSwapchainLayout const layout = desired_video_layout(frame.width, frame.height);
    if (video_swapchain_created && !video_swapchain.matches(layout)) {
      video_swapchain.destroy();
      video_swapchain_created = false;
      video_ready = false;
      sample_pending = false;
    }
    if (!video_swapchain_created) {
      if (layout.source_horizontal_fov > 0.0f && layout.source_vertical_fov > 0.0f) {
        GG_INFO("Video spherical layout: source={}x{} backing={}x{} rect={}x{}+{},{} fov={:.2f}x{:.2f}deg mode={}",
                layout.source_width,
                layout.source_height,
                layout.output_width,
                layout.output_height,
                layout.source_rect_width,
                layout.source_rect_height,
                layout.source_rect_x,
                layout.source_rect_y,
                layout.source_horizontal_fov * 180.0f / kPi,
                layout.source_vertical_fov * 180.0f / kPi,
                xr.equirect_v2_supported() ? "equirect2-finite-patch" : "equirect-v1-transparent-backing");
      }
      if (!video_swapchain.create(xr.instance(), xr.session(), color_format, layout)) {
        counters.texture_update_failures.increment();
        sample_pending = false;
        return;
      }
      video_swapchain_created = true;
    }
    if (!video_swapchain.update(frame, hud_config.video.padded_sphere_color)) {
      counters.texture_update_failures.increment();
      sample_pending = false;
      return;
    }
    counters.frames_submitted.increment();
    latest_presented.frame_id = frame.frame_id;
    latest_presented.rtp_timestamp = frame.rtp_timestamp;
    latest_presented.stamps.blt_queued = video_swapchain.last_blt_queued();
    latest_presented.stamps.d3d_copy_gpu_ms = video_swapchain.last_copy_gpu_ms();
    latest_presented.stamps.d3d_blt_gpu_ms = video_swapchain.last_blt_gpu_ms();
    latest_presented.stamps.gl_draw_gpu_ms = video_swapchain.last_gl_draw_gpu_ms();
    video_ready = true;
    sample_pending = true;
  }

  void present_frame() {
    counters.present_calls.increment();
    if (!frame_begun) {
      return;
    }
    XrFrameState const fs = frame_state;

    std::array<XrCompositionLayerBaseHeader const*, 3> layers{};
    std::uint32_t layer_count = 0;
    bool presented = false;
    video::FrameTrace sample{};
    XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};

    if (fs.shouldRender) {
      XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
      vli.viewConfigurationType = view_type;
      vli.displayTime = fs.predictedDisplayTime;
      vli.space = xr.local_space();

      for (auto& view : frame_views) {
        view = XrView{XR_TYPE_VIEW};
      }
      uint32_t located = 0;
      XrViewState vs{XR_TYPE_VIEW_STATE};
      if (auto r = xrLocateViews(
              xr.session(), &vli, &vs, static_cast<uint32_t>(frame_views.size()), &located, frame_views.data());
          XR_FAILED(r)) {
        char buf[XR_MAX_RESULT_STRING_SIZE]{};
        GG_ERROR("xrLocateViews failed: {}", xr_result_str(xr.instance(), r, buf));
        quit_requested = true;
      }

      bool const pose_valid =
          (vs.viewStateFlags & (XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT)) ==
          (XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT);

      if (pose_valid && !quit_requested) {
        for (size_t i = 0; i < swapchains.size(); ++i) {
          uint32_t img_index = 0;
          XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
          if (auto r = xrAcquireSwapchainImage(swapchains[i].handle, &ai, &img_index); XR_FAILED(r)) {
            char buf[XR_MAX_RESULT_STRING_SIZE]{};
            GG_ERROR("xrAcquireSwapchainImage[{}] failed: {}", i, xr_result_str(xr.instance(), r, buf));
            quit_requested = true;
            break;
          }

          XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
          wi.timeout = XR_INFINITE_DURATION;
          if (auto r = xrWaitSwapchainImage(swapchains[i].handle, &wi); XR_FAILED(r)) {
            char buf[XR_MAX_RESULT_STRING_SIZE]{};
            GG_ERROR("xrWaitSwapchainImage[{}] failed: {}", i, xr_result_str(xr.instance(), r, buf));
            quit_requested = true;
            break;
          }

          glBindFramebuffer(GL_FRAMEBUFFER, swapchains[i].fbos[img_index]);
          glViewport(0, 0, swapchains[i].width, swapchains[i].height);
          glClearColor(0.05f, 0.10f, 0.20f, 1.0f);
          glClear(GL_COLOR_BUFFER_BIT);

          XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
          if (auto r = xrReleaseSwapchainImage(swapchains[i].handle, &ri); XR_FAILED(r)) {
            char buf[XR_MAX_RESULT_STRING_SIZE]{};
            GG_ERROR("xrReleaseSwapchainImage[{}] failed: {}", i, xr_result_str(xr.instance(), r, buf));
            quit_requested = true;
            break;
          }

          frame_proj_views[i] = XrCompositionLayerProjectionView{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
          frame_proj_views[i].pose = frame_views[i].pose;
          frame_proj_views[i].fov = frame_views[i].fov;
          frame_proj_views[i].subImage.swapchain = swapchains[i].handle;
          frame_proj_views[i].subImage.imageRect.offset = {0, 0};
          frame_proj_views[i].subImage.imageRect.extent = {swapchains[i].width, swapchains[i].height};
        }

        if (!quit_requested) {
          proj.space = xr.local_space();
          proj.viewCount = static_cast<uint32_t>(frame_proj_views.size());
          proj.views = frame_proj_views.data();
          layers[layer_count++] = reinterpret_cast<XrCompositionLayerBaseHeader*>(&proj);
        }
      }
    }

    // Composition-layer storage. The layers[] array hands const pointers into
    // these structs to xrEndFrame, so they must outlive that call.
    XrCompositionLayerQuad video_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerEquirect2KHR video_equirect2{XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR};
    XrCompositionLayerEquirectKHR video_equirect_v1{XR_TYPE_COMPOSITION_LAYER_EQUIRECT_KHR};
    XrCompositionLayerCylinderKHR video_cylinder{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
    XrCompositionLayerQuad hud_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerEquirect2KHR hud_equirect2{XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR};
    XrCompositionLayerEquirectKHR hud_equirect_v1{XR_TYPE_COMPOSITION_LAYER_EQUIRECT_KHR};
    XrCompositionLayerCylinderKHR hud_cylinder{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};

    // A radius of 0.0 means the display should be flat. Microscopic radii
    // turn curved layers into a nearly full wrap, so keep those flat.
    constexpr XrCompositionLayerFlags kHudAlphaFlags = kAlphaBlendFlags;

    auto add_panel = [&](hud::PanelConfig const& cfg,
                         XrSwapchain swapchain,
                         int swap_w,
                         int swap_h,
                         float meters_w,
                         float aspect,
                         XrCompositionLayerFlags flags,
                         XrCompositionLayerQuad& quad_storage,
                         XrCompositionLayerEquirect2KHR& equirect2_storage,
                         XrCompositionLayerEquirectKHR& equirect_v1_storage,
                         XrCompositionLayerCylinderKHR& cylinder_storage,
                         LayerType& last_type,
                         char const* panel_name) {
      XrSpace const space = (cfg.placement == hud::HudPlacement::HeadLocked) ? xr.view_space() : xr.local_space();
      bool const has_source_fov = cfg.source_horizontal_fov_deg > 0.0f;
      float const panel_radius = cfg.radius > kMinCurvedRadius ? cfg.radius : cfg.depth;
      SphericalPanelGeometry const geometry = render::spherical_panel_geometry(
          Vec3{.x = cfg.x_offset, .y = cfg.y_offset, .z = 0.0f},
          panel_radius,
          cfg.pitch,
          cfg.yaw,
          cfg.roll,
          meters_w,
          aspect,
          cfg.source_horizontal_fov_deg,
          cfg.source_vertical_fov_deg);
      XrQuaternionf const orientation = geometry.orientation.to_quaternion();
      AngularExtent const extent = geometry.visible_extent;
      XrCompositionLayerFlags const equirect_flags = has_source_fov ? (flags | kAlphaBlendFlags) : flags;

      LayerType const selected_type = select_layer_type(panel_name, cfg);
      if (selected_type == LayerType::Equirect2) {
        XrVector3f const sphere_center = render::to_xr(geometry.sphere.center);
        equirect2_storage = render::build_equirect2_layer(
            space, swapchain, swap_w, swap_h, sphere_center, orientation, extent, geometry.sphere.radius, equirect_flags);
        layers[layer_count++] = reinterpret_cast<XrCompositionLayerBaseHeader*>(&equirect2_storage);
      } else if (selected_type == LayerType::Equirect) {
        XrVector3f const sphere_center = render::to_xr(geometry.sphere.center);
        equirect_v1_storage = render::build_equirect_v1_layer(
            space, swapchain, swap_w, swap_h, sphere_center, orientation, geometry.sphere.radius, equirect_flags);
        layers[layer_count++] = reinterpret_cast<XrCompositionLayerBaseHeader*>(&equirect_v1_storage);
      } else if (selected_type == LayerType::Cylinder) {
        XrVector3f const position{cfg.x_offset, cfg.y_offset, -cfg.depth};
        cylinder_storage = render::build_cylinder_layer(
            space, swapchain, swap_w, swap_h, position, orientation, extent, panel_radius, flags);
        layers[layer_count++] = reinterpret_cast<XrCompositionLayerBaseHeader*>(&cylinder_storage);
      } else {
        XrVector3f const position{cfg.x_offset, cfg.y_offset, -cfg.depth};
        float const quad_w = has_source_fov ? 2.0f * cfg.depth * std::tan(extent.horizontal * 0.5f) : meters_w;
        float const quad_h =
            has_source_fov ? 2.0f * cfg.depth * std::tan(extent.vertical * 0.5f) : meters_w / aspect;
        quad_storage = render::build_quad_layer(space, swapchain, swap_w, swap_h, position, quad_w, quad_h);
        quad_storage.pose.orientation = orientation;
        quad_storage.layerFlags = flags;
        layers[layer_count++] = reinterpret_cast<XrCompositionLayerBaseHeader*>(&quad_storage);
      }

      if (selected_type != last_type) {
        char const* type_str = "unknown";
        if (selected_type == LayerType::Equirect2) type_str = "equirect2";
        else if (selected_type == LayerType::Equirect) type_str = "equirect";
        else if (selected_type == LayerType::Cylinder) type_str = "cylinder";
        else if (selected_type == LayerType::Flat) type_str = "flat";
        GG_INFO("Selected {} layer type for {} (space={}, fov={:.2f}x{:.2f}deg radius={:.2f})",
                type_str,
                panel_name,
                cfg.placement == hud::HudPlacement::HeadLocked ? "view" : "local",
                extent.horizontal * 180.0f / kPi,
                extent.vertical * 180.0f / kPi,
                geometry.sphere.radius);
        last_type = selected_type;
      }
    };

    if (video_ready && hud_config.video.visible) {
      float const aspect =
          static_cast<float>(video_swapchain.source_width()) / static_cast<float>(video_swapchain.source_height());
      float const meters_w = 3.2f * hud_config.video.scale;
      add_panel(hud_config.video,
                video_swapchain.handle(),
                video_swapchain.width(),
                video_swapchain.height(),
                meters_w,
                aspect,
                0,
                video_quad,
                video_equirect2,
                video_equirect_v1,
                video_cylinder,
                last_video_layer_type,
                "video");
    }

    if (hud_ready_to_submit && hud_config.metrics.visible) {
      // Alpha flags let the runtime see the canvas's transparent areas (cleared
      // regions, semi-transparent panel backgrounds) instead of compositing the
      // swapchain as opaque.
      constexpr float kHudAspect = 2.0f;
      float const meters_w = 1.6f * hud_config.metrics.scale;
      add_panel(hud_config.metrics,
                hud_swapchain.handle(),
                hud_swapchain.width(),
                hud_swapchain.height(),
                meters_w,
                kHudAspect,
                kHudAlphaFlags,
                hud_quad,
                hud_equirect2,
                hud_equirect_v1,
                hud_cylinder,
                last_hud_layer_type,
                "metrics");
    }

    if (hud_config.mavlink_visible) {
      // TODO: Render native MAVLink composition layers (e.g. artificial horizon, flight telemetry) here in the future.
    }

    if (video_ready && sample_pending) {
      latest_presented.stamps.render_submit = base::now();
      sample = latest_presented;
      presented = true;
      sample_pending = false;
    }

    XrFrameEndInfo fei{XR_TYPE_FRAME_END_INFO};
    fei.displayTime = fs.predictedDisplayTime;
    fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    fei.layerCount = layer_count;
    fei.layers = layer_count == 0 ? nullptr : layers.data();
    if (auto r = xrEndFrame(xr.session(), &fei); XR_FAILED(r)) {
      char buf[XR_MAX_RESULT_STRING_SIZE]{};
      GG_ERROR("xrEndFrame failed: {}", xr_result_str(xr.instance(), r, buf));
      quit_requested = true;
      sample_pending = false;
      frame_begun = false;
      return;
    }
    frame_begun = false;
    if (presented) {
      sample.stamps.present_returned = base::now();
      counters.frames_presented.increment();
      (void)frame_traces.publish(sample);
    }
  }

  [[nodiscard]] MetricsSnapshot snapshot() const noexcept {
    return MetricsSnapshot{
        .frames_submitted = counters.frames_submitted.load(),
        .frames_presented = counters.frames_presented.load(),
        .texture_update_failures = counters.texture_update_failures.load(),
        .present_calls = counters.present_calls.load(),
    };
  }

  void shutdown() noexcept {
    if (gl) {
      video_swapchain.destroy();
      video_swapchain_created = false;
      video_ready = false;
      sample_pending = false;
      hud_swapchain.destroy();
      hud_swapchain_ready = false;
      hud_ready_to_submit = false;
      if (hud_renderer_ready) {
        hud_renderer.shutdown();
        hud_renderer_ready = false;
      }
      for (auto& sc : swapchains) {
        if (!sc.fbos.empty()) {
          glDeleteFramebuffers(static_cast<GLsizei>(sc.fbos.size()), sc.fbos.data());
          sc.fbos.clear();
        }
      }
    }
    for (auto& sc : swapchains) {
      if (sc.handle != XR_NULL_HANDLE) {
        xrDestroySwapchain(sc.handle);
        sc.handle = XR_NULL_HANDLE;
      }
    }
    swapchains.clear();
    view_configs.clear();
    xr.destroy();
    gl.reset();
  }
};

XrRenderer::XrRenderer(metrics::FrameTracePublisher frame_traces, hud::HudConfig initial_hud)
    : impl_{std::make_unique<Impl>(frame_traces, initial_hud)} {}

XrRenderer::~XrRenderer() = default;

bool XrRenderer::initialize() {
  return impl_->initialize();
}

bool XrRenderer::wait_frame() {
  return impl_->wait_frame();
}

void XrRenderer::submit_video_frame(video::DecodedFrame& frame) {
  impl_->submit_video_frame(frame);
}

void XrRenderer::update_hud(hud::HudState const& state) noexcept {
  impl_->update_hud(state);
}

void XrRenderer::present_frame() {
  impl_->present_frame();
}

MetricsSnapshot XrRenderer::snapshot() const noexcept {
  return impl_->snapshot();
}

bool XrRenderer::wants_to_quit() const noexcept {
  return impl_->quit_requested;
}

void XrRenderer::shutdown() noexcept {
  if (impl_) {
    impl_->shutdown();
  }
}

}  // namespace gargoyle::render
