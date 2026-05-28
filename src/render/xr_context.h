#pragma once

// Thin wrapper around the OpenXR instance/system/session handles.

#include <cstdint>

#define XR_USE_GRAPHICS_API_OPENGL
#ifdef _WIN32
#define XR_USE_PLATFORM_WIN32
// OpenXR's Win32 section of openxr_platform.h references:
//   - HDC / HGLRC / LARGE_INTEGER (from windows.h)
//   - IUnknown (COM type; lives in unknwn.h, normally pulled in via ole2.h
//     but excluded when the project defines WIN32_LEAN_AND_MEAN globally).
// Both headers must be visible *before* openxr_platform.h is first parsed.
#include <unknwn.h>
#include <windows.h>
#endif
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace gargoyle::render {

// Platform-specific GL binding struct passed into xrCreateSession.
// Populated by the platform GL-context code
struct XrGraphicsBindingGl {
#ifdef _WIN32
  XrGraphicsBindingOpenGLWin32KHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR};
#else
  XrGraphicsBindingOpenGLXlibKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR};
#endif
};

class XrContext {
 public:
  XrContext() = default;
  ~XrContext();
  XrContext(XrContext const&) = delete;
  XrContext& operator=(XrContext const&) = delete;

  // Each of these logs the failing XR call (with xrResultToString) and returns
  // false on error. Callers should bail to main() on false.
  bool create_instance();
  bool select_system();
  bool create_session(XrGraphicsBindingGl const& gl_binding);

  // Drains the XR event queue. Handles session state transitions (begin/end)
  // internally. Returns false when the app should exit (EXITING, LOSS_PENDING,
  // explicit request_exit(), or a fatal XR error).
  bool poll_events();

  void request_exit() noexcept;
  void destroy() noexcept;

  [[nodiscard]] XrInstance instance() const noexcept {
    return m_instance;
  }

  [[nodiscard]] XrSystemId system() const noexcept {
    return m_system;
  }

  [[nodiscard]] XrSession session() const noexcept {
    return m_session;
  }

  [[nodiscard]] XrSpace local_space() const noexcept {
    return m_local_space;
  }

  [[nodiscard]] XrSpace view_space() const noexcept {
    return m_view_space;
  }

  [[nodiscard]] XrSessionState state() const noexcept {
    return m_session_state;
  }

  [[nodiscard]] bool running() const noexcept {
    return m_running;
  }

  [[nodiscard]] bool cylinder_supported() const noexcept {
    return m_cylinder_supported;
  }

  [[nodiscard]] bool equirect_v1_supported() const noexcept {
    return m_equirect_v1_supported;
  }

  [[nodiscard]] bool equirect_v2_supported() const noexcept {
    return m_equirect_v2_supported;
  }

  [[nodiscard]] std::uint32_t max_swapchain_image_width() const noexcept {
    return m_max_swapchain_image_width;
  }

  [[nodiscard]] std::uint32_t max_swapchain_image_height() const noexcept {
    return m_max_swapchain_image_height;
  }

 private:
  XrInstance m_instance = XR_NULL_HANDLE;
  XrSystemId m_system = XR_NULL_SYSTEM_ID;
  XrSession m_session = XR_NULL_HANDLE;
  XrSpace m_local_space = XR_NULL_HANDLE;
  XrSpace m_view_space = XR_NULL_HANDLE;
  XrSessionState m_session_state = XR_SESSION_STATE_UNKNOWN;
  bool m_running = false;
  bool m_exit_requested = false;
  bool m_cylinder_supported = false;
  bool m_equirect_v1_supported = false;
  bool m_equirect_v2_supported = false;
  std::uint32_t m_max_swapchain_image_width = 0;
  std::uint32_t m_max_swapchain_image_height = 0;
};

}  // namespace gargoyle::render
