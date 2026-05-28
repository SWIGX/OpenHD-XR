#pragma once

// XR_CHECK(instance, expr)
//   Evaluates an OpenXR call. On failure (XR_FAILED), logs the call text and
//   the decoded XrResult string via GG_ERROR, then returns `false` from the
//   enclosing function. The enclosing function must return bool.
//
// The helper xr_result_str() uses xrResultToString when an instance is
// available, and falls back to a numeric form for pre-instance-creation calls.
// The buffer lives on the caller's stack - no allocation on the error path.

#include <format>

#include "base/log.h"

#define XR_USE_GRAPHICS_API_OPENGL
#include <openxr/openxr.h>

namespace gargoyle::render {

inline char const* xr_result_str(XrInstance instance, XrResult r, char (&buf)[XR_MAX_RESULT_STRING_SIZE]) {
  if (instance != XR_NULL_HANDLE) {
    xrResultToString(instance, r, buf);
  } else {
    auto [out, _] = std::format_to_n(buf, sizeof(buf) - 1, "XrResult({})", static_cast<int>(r));
    *out = '\0';
  }
  return buf;
}

}  // namespace gargoyle::render

#define XR_CHECK(instance, expr)                                                                                       \
  do {                                                                                                                 \
    XrResult _xr_r = (expr);                                                                                           \
    if (XR_FAILED(_xr_r)) {                                                                                            \
      char _xr_buf[XR_MAX_RESULT_STRING_SIZE]{};                                                                       \
      GG_ERROR(#expr " failed: {}", ::gargoyle::render::xr_result_str((instance), _xr_r, _xr_buf));                    \
      return false;                                                                                                    \
    }                                                                                                                  \
  } while (0)
