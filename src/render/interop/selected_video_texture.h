#pragma once

// Platform-conditional alias for the VideoTexture impl in this build.
// Windows -> D3D11GlInteropTexture (WGL_NV_DX_interop2 against the
// FFmpeg-allocated D3D11 texture). Linux -> DmaBufEglTexture (EGLImage
// over a VA-API DMA-BUF export).

#if defined(_WIN32)
#include "render/interop/d3d11_gl_interop_texture.h"
namespace gargoyle::render {
using SelectedVideoTexture = D3D11GlInteropTexture;
}
#elif defined(__linux__)
#include "render/interop/dmabuf_egl_texture.h"
namespace gargoyle::render {
using SelectedVideoTexture = DmaBufEglTexture;
}
#else
#error "No video texture backend for this platform"
#endif
