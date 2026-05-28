#include "render/xr_context.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "base/log.h"
#include "render/xr_check.h"

namespace gargoyle::render {
XrContext::~XrContext() {
  destroy();
}

bool XrContext::create_instance() {
  // Enumerate available extensions so we can verify OpenGL support is present.
  uint32_t count = 0;
  xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr);
  std::vector<XrExtensionProperties> all(count, {XR_TYPE_EXTENSION_PROPERTIES});
  xrEnumerateInstanceExtensionProperties(nullptr, count, &count, all.data());

  auto has = [&](char const* name) {
    return std::ranges::any_of(all, [name](auto const& e) { return std::strcmp(e.extensionName, name) == 0; });
  };

  std::vector<char const*> exts;
  if (!has(XR_KHR_OPENGL_ENABLE_EXTENSION_NAME)) {
    GG_ERROR("runtime does not support XR_KHR_opengl_enable");
    return false;
  }
  exts.push_back(XR_KHR_OPENGL_ENABLE_EXTENSION_NAME);

  if (has(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME)) {
    exts.push_back(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
    m_cylinder_supported = true;
  }

  if (has(XR_KHR_COMPOSITION_LAYER_EQUIRECT2_EXTENSION_NAME)) {
    exts.push_back(XR_KHR_COMPOSITION_LAYER_EQUIRECT2_EXTENSION_NAME);
    m_equirect_v2_supported = true;
  }

  if (has(XR_KHR_COMPOSITION_LAYER_EQUIRECT_EXTENSION_NAME)) {
    exts.push_back(XR_KHR_COMPOSITION_LAYER_EQUIRECT_EXTENSION_NAME);
    m_equirect_v1_supported = true;
  }

  XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
  info.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
  ::strcpy_s(info.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "gargoyle");
  info.applicationInfo.applicationVersion = 1;
  ::strcpy_s(info.applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "gargoyle");
  info.applicationInfo.engineVersion = 1;
  info.enabledExtensionCount = static_cast<uint32_t>(exts.size());
  info.enabledExtensionNames = exts.data();

  XR_CHECK(XR_NULL_HANDLE, xrCreateInstance(&info, &m_instance));

  XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
  xrGetInstanceProperties(m_instance, &ip);
  GG_INFO("OpenXR runtime: {} {}.{}.{}",
          ip.runtimeName,
          XR_VERSION_MAJOR(ip.runtimeVersion),
          XR_VERSION_MINOR(ip.runtimeVersion),
          XR_VERSION_PATCH(ip.runtimeVersion));
  return true;
}

bool XrContext::select_system() {
  XrSystemGetInfo sg{XR_TYPE_SYSTEM_GET_INFO};
  sg.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  XR_CHECK(m_instance, xrGetSystem(m_instance, &sg, &m_system));

  XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
  XR_CHECK(m_instance, xrGetSystemProperties(m_instance, m_system, &properties));
  m_max_swapchain_image_width = properties.graphicsProperties.maxSwapchainImageWidth;
  m_max_swapchain_image_height = properties.graphicsProperties.maxSwapchainImageHeight;
  GG_INFO("OpenXR layer support: equirect2={}, equirect={}, cylinder={}, max_swapchain={}x{}",
          m_equirect_v2_supported,
          m_equirect_v1_supported,
          m_cylinder_supported,
          m_max_swapchain_image_width,
          m_max_swapchain_image_height);
  return true;
}

bool XrContext::create_session(XrGraphicsBindingGl const& gl_binding) {
  XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
  sci.next = &gl_binding.binding;
  sci.systemId = m_system;
  XR_CHECK(m_instance, xrCreateSession(m_instance, &sci, &m_session));

  XrReferenceSpaceCreateInfo ri{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  ri.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
  ri.poseInReferenceSpace = {{0, 0, 0, 1}, {0, 0, 0}};
  XR_CHECK(m_instance, xrCreateReferenceSpace(m_session, &ri, &m_local_space));

  XrReferenceSpaceCreateInfo vi{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  vi.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
  vi.poseInReferenceSpace = {{0, 0, 0, 1}, {0, 0, 0}};
  XR_CHECK(m_instance, xrCreateReferenceSpace(m_session, &vi, &m_view_space));
  return true;
}

bool XrContext::poll_events() {
  XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
  while (true) {
    ev = {XR_TYPE_EVENT_DATA_BUFFER};
    XrResult const r = xrPollEvent(m_instance, &ev);
    if (r == XR_EVENT_UNAVAILABLE)
      break;
    if (XR_FAILED(r)) {
      char buf[XR_MAX_RESULT_STRING_SIZE]{};
      GG_ERROR("xrPollEvent failed: {}", xr_result_str(m_instance, r, buf));
      return false;
    }

    if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
      auto const& s = *reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
      m_session_state = s.state;
      GG_DEBUG("XR session state -> {}", static_cast<int>(s.state));

      if (s.state == XR_SESSION_STATE_READY) {
        XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
        bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        XR_CHECK(m_instance, xrBeginSession(m_session, &bi));
        m_running = true;
      } else if (s.state == XR_SESSION_STATE_STOPPING) {
        XR_CHECK(m_instance, xrEndSession(m_session));
        m_running = false;
      } else if (s.state == XR_SESSION_STATE_EXITING || s.state == XR_SESSION_STATE_LOSS_PENDING) {
        return false;
      }
    } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
      GG_WARN("XR instance loss pending");
      return false;
    }
  }
  return !m_exit_requested;
}

void XrContext::request_exit() noexcept {
  if (m_session != XR_NULL_HANDLE && m_running) {
    xrRequestExitSession(m_session);
  }
  m_exit_requested = true;
}

void XrContext::destroy() noexcept {
  if (m_view_space != XR_NULL_HANDLE) {
    xrDestroySpace(m_view_space);
    m_view_space = XR_NULL_HANDLE;
  }
  if (m_local_space != XR_NULL_HANDLE) {
    xrDestroySpace(m_local_space);
    m_local_space = XR_NULL_HANDLE;
  }
  if (m_session != XR_NULL_HANDLE) {
    xrDestroySession(m_session);
    m_session = XR_NULL_HANDLE;
  }
  if (m_instance != XR_NULL_HANDLE) {
    xrDestroyInstance(m_instance);
    m_instance = XR_NULL_HANDLE;
  }
}

}  // namespace gargoyle::render
