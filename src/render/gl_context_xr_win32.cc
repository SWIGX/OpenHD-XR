// Win32 WGL bootstrap for the OpenXR renderer.
//
// Creating a modern (4.6 core) GL context on Windows is a two-phase dance:
//
//   Phase 1 - "dummy" context
//     Old-style WGL can only produce a legacy context, but we need that
//     legacy context current on some HDC before wglGetProcAddress can hand
//     back modern entry points like wglCreateContextAttribsARB. So we:
//       - register a throwaway window class
//       - create an invisible dummy HWND + HDC
//       - ChoosePixelFormat / SetPixelFormat for something generic
//       - wglCreateContext + wglMakeCurrent
//       - gladLoaderLoadWGL(hdc) to resolve wglCreateContextAttribsARB
//       - tear the dummy down
//
//   Phase 2 - real context
//     Create a proper (still invisible) window, set a pixel format, then
//     call wglCreateContextAttribsARB asking for OpenGL 4.6 core. Make it
//     current and load the GL function table via gladLoaderLoadGL.
//
// We then hand the HDC + HGLRC to OpenXR via XrGraphicsBindingOpenGLWin32KHR.
// OpenXR's `req` bounds the API version range; we aim at 4.6 (the runtime
// will reject anything outside [min_api_version, max_api_version]).
//
// References: Khronos OpenXR-SDK hello_xr `graphicsplugin_opengl.cpp`, and
// the OpenGL wiki "Creating an OpenGL Context (WGL)".

#include <glad/gl.h>
#include <glad/wgl.h>
#include <openxr/openxr.h>
#include <windows.h>

#include "base/log.h"
#include "render/gl_context.h"

// glad's WGL generation only pulled in WGL_ARB_create_context, not the
// companion extension WGL_ARB_create_context_profile that adds the
// "core vs compatibility" attribute enums. The values themselves are
// stable registry constants (Khronos WGL registry, promoted to ARB in
// OpenGL 3.2). Define them locally rather than regenerating the vendored
// glad loader for two tokens.
#ifndef WGL_CONTEXT_PROFILE_MASK_ARB
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#endif
#ifndef WGL_CONTEXT_CORE_PROFILE_BIT_ARB
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001
#endif

namespace gargoyle::render {

struct GlContextHandle {
  HWND hwnd = nullptr;
  HDC hdc = nullptr;
  HGLRC hglrc = nullptr;
  ATOM wndclass = 0;
};

namespace {

constexpr wchar_t kWndClassName[] = L"GargoyleXrGlWindow";

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  return ::DefWindowProcW(hwnd, msg, wp, lp);
}

// Boilerplate PIXELFORMATDESCRIPTOR used for both phases. The runtime
// generally ignores the specific values as long as SUPPORT_OPENGL is set.
PIXELFORMATDESCRIPTOR default_pfd() {
  PIXELFORMATDESCRIPTOR pfd{};
  pfd.nSize = sizeof(pfd);
  pfd.nVersion = 1;
  pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  pfd.iPixelType = PFD_TYPE_RGBA;
  pfd.cColorBits = 32;
  pfd.cDepthBits = 24;
  pfd.cStencilBits = 8;
  pfd.iLayerType = PFD_MAIN_PLANE;
  return pfd;
}

ATOM register_class() {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_OWNDC;  // each HDC is private - required for a stable GL context
  wc.lpfnWndProc = wnd_proc;
  wc.hInstance = ::GetModuleHandleW(nullptr);
  wc.lpszClassName = kWndClassName;
  return ::RegisterClassExW(&wc);
}

// Runs phase 1: returns true on success after loading WGL ARB entry points.
// Caller still has to destroy the dummy resources.
struct DummyCtx {
  HWND hwnd = nullptr;
  HDC hdc = nullptr;
  HGLRC hglrc = nullptr;
};

bool create_dummy(DummyCtx& out) {
  out.hwnd = ::CreateWindowExW(0,
                               kWndClassName,
                               L"gargoyle-dummy-gl",
                               WS_OVERLAPPEDWINDOW,
                               CW_USEDEFAULT,
                               CW_USEDEFAULT,
                               1,
                               1,
                               nullptr,
                               nullptr,
                               ::GetModuleHandleW(nullptr),
                               nullptr);
  if (!out.hwnd) {
    GG_ERROR("CreateWindow (dummy) failed: {}", ::GetLastError());
    return false;
  }

  out.hdc = ::GetDC(out.hwnd);
  if (!out.hdc) {
    GG_ERROR("GetDC (dummy) failed");
    return false;
  }

  PIXELFORMATDESCRIPTOR pfd = default_pfd();
  int pf = ::ChoosePixelFormat(out.hdc, &pfd);
  if (!pf || !::SetPixelFormat(out.hdc, pf, &pfd)) {
    GG_ERROR("ChoosePixelFormat/SetPixelFormat (dummy) failed: {}", ::GetLastError());
    return false;
  }

  out.hglrc = ::wglCreateContext(out.hdc);
  if (!out.hglrc || !::wglMakeCurrent(out.hdc, out.hglrc)) {
    GG_ERROR("wglCreateContext/MakeCurrent (dummy) failed: {}", ::GetLastError());
    return false;
  }

  if (!gladLoaderLoadWGL(out.hdc)) {
    GG_ERROR("gladLoaderLoadWGL failed");
    return false;
  }
  return true;
}

void destroy_dummy(DummyCtx& d) {
  if (d.hglrc) {
    ::wglMakeCurrent(nullptr, nullptr);
    ::wglDeleteContext(d.hglrc);
  }
  if (d.hwnd && d.hdc) {
    ::ReleaseDC(d.hwnd, d.hdc);
  }
  if (d.hwnd) {
    ::DestroyWindow(d.hwnd);
  }
  d = {};
}

int version_major(uint64_t v) {
  return static_cast<int>(XR_VERSION_MAJOR(v));
}

int version_minor(uint64_t v) {
  return static_cast<int>(XR_VERSION_MINOR(v));
}

}  // namespace

GlContextPtr create_xr_gl_context(XrGlRequirements const& req, XrGraphicsBindingGl& out_binding) {
  auto ctx = GlContextPtr(new GlContextHandle{}, &destroy_gl_context);

  ctx->wndclass = register_class();
  if (!ctx->wndclass) {
    GG_ERROR("RegisterClass failed: {}", ::GetLastError());
    return {nullptr, &destroy_gl_context};
  }

  // Phase 1: dummy context to load WGL ARB extensions.
  DummyCtx dummy;
  bool ok = create_dummy(dummy);
  destroy_dummy(dummy);  // phase-1 resources are temporary regardless of outcome
  if (!ok) {
    return {nullptr, &destroy_gl_context};
  }

  // Phase 2: real window + real GL context.
  ctx->hwnd = ::CreateWindowExW(0,
                                kWndClassName,
                                L"gargoyle-xr-gl",
                                WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT,
                                CW_USEDEFAULT,
                                1,
                                1,
                                nullptr,
                                nullptr,
                                ::GetModuleHandleW(nullptr),
                                nullptr);
  if (!ctx->hwnd) {
    GG_ERROR("CreateWindow failed: {}", ::GetLastError());
    return {nullptr, &destroy_gl_context};
  }

  ctx->hdc = ::GetDC(ctx->hwnd);
  PIXELFORMATDESCRIPTOR pfd = default_pfd();
  int pf = ::ChoosePixelFormat(ctx->hdc, &pfd);
  if (!pf || !::SetPixelFormat(ctx->hdc, pf, &pfd)) {
    GG_ERROR("ChoosePixelFormat/SetPixelFormat failed: {}", ::GetLastError());
    return {nullptr, &destroy_gl_context};
  }

  // Ask for the lowest GL version the runtime accepts that is >= 4.6 core,
  // but never below req.min_api_version. We target 4.6 unless the runtime
  // explicitly caps us below it.
  int want_major = 4;
  int want_minor = 6;
  if (req.max_api_version != 0) {
    int const mx_major = version_major(req.max_api_version);
    int const mx_minor = version_minor(req.max_api_version);
    if (mx_major < want_major || (mx_major == want_major && mx_minor < want_minor)) {
      want_major = mx_major;
      want_minor = mx_minor;
    }
  }

  int const attribs[] = {
      WGL_CONTEXT_MAJOR_VERSION_ARB,
      want_major,
      WGL_CONTEXT_MINOR_VERSION_ARB,
      want_minor,
      WGL_CONTEXT_PROFILE_MASK_ARB,
      WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
      0,
  };
  ctx->hglrc = wglCreateContextAttribsARB(ctx->hdc, nullptr, attribs);
  if (!ctx->hglrc) {
    GG_ERROR("wglCreateContextAttribsARB failed (requested GL {}.{}): {}", want_major, want_minor, ::GetLastError());
    return {nullptr, &destroy_gl_context};
  }

  if (!::wglMakeCurrent(ctx->hdc, ctx->hglrc)) {
    GG_ERROR("wglMakeCurrent failed: {}", ::GetLastError());
    return {nullptr, &destroy_gl_context};
  }

  if (!gladLoaderLoadGL()) {
    GG_ERROR("gladLoaderLoadGL failed");
    return {nullptr, &destroy_gl_context};
  }

  GG_INFO("XR GL context: {} (GL {}.{} requested)",
          reinterpret_cast<char const*>(glGetString(GL_VERSION)),
          want_major,
          want_minor);

  out_binding.binding.hDC = ctx->hdc;
  out_binding.binding.hGLRC = ctx->hglrc;
  return ctx;
}

void make_current(GlContextHandle& ctx) {
  if (!::wglMakeCurrent(ctx.hdc, ctx.hglrc)) {
    GG_ERROR("wglMakeCurrent (reassert) failed: {}", ::GetLastError());
  }
}

void destroy_gl_context(GlContextHandle* ctx) {
  if (!ctx)
    return;
  if (ctx->hglrc) {
    ::wglMakeCurrent(nullptr, nullptr);
    ::wglDeleteContext(ctx->hglrc);
  }
  if (ctx->hwnd && ctx->hdc) {
    ::ReleaseDC(ctx->hwnd, ctx->hdc);
  }
  if (ctx->hwnd) {
    ::DestroyWindow(ctx->hwnd);
  }
  if (ctx->wndclass) {
    ::UnregisterClassW(kWndClassName, ::GetModuleHandleW(nullptr));
  }
  delete ctx;
}

}  // namespace gargoyle::render
