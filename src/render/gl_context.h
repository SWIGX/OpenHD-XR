#pragma once

// Platform-native OpenGL context creation for the XR renderer.
//
// FlatRenderer uses SDL's GL context, but OpenXR's xrCreateSession needs to
// be handed a native HDC/HGLRC (Win32) or GLX handles (Linux). SDL does not
// expose those in a shape compatible with XrGraphicsBindingOpenGL*. So this
// module creates a second GL context via the raw platform API and returns
// it in a form suitable for XR session creation.

#include <memory>

#include "render/xr_context.h"

namespace gargoyle::render {

// Opaque per-platform context owner. Definition lives in the platform .cc.
struct GlContextHandle;

// Custom deleter so unique_ptr can hold the opaque type without needing the
// full definition here.
using GlContextPtr = std::unique_ptr<GlContextHandle, void (*)(GlContextHandle*)>;

// OpenXR's minimum/maximum supported GL API version, as reported by
// xrGetOpenGLGraphicsRequirementsKHR. Values are XR_MAKE_VERSION-encoded.
struct XrGlRequirements {
  uint64_t min_api_version = 0;
  uint64_t max_api_version = 0;
};

// Creates a GL 4.6 core-profile context satisfying `req`, makes it current,
// and fills `out_binding` with the platform-specific handles that
// xrCreateSession needs. Logs via GG_ERROR and returns a null pointer on
// failure.
GlContextPtr create_xr_gl_context(XrGlRequirements const& req, XrGraphicsBindingGl& out_binding);

// Makes the given context current on the calling thread. Used from
// XrRenderer when we need to re-assert currency (e.g. before rendering on a
// thread other than the creator).
void make_current(GlContextHandle& ctx);

// Matches the deleter signature for GlContextPtr.
void destroy_gl_context(GlContextHandle* ctx);

}  // namespace gargoyle::render
