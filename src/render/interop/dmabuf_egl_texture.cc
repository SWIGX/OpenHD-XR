#include "render/interop/dmabuf_egl_texture.h"

#include "base/log.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <glad/gl.h>
#include <unistd.h>
#include <va/va.h>
#include <va/va_drmcommon.h>

#include <array>
#include <cstddef>

namespace gargoyle::render {

namespace {

void close_exported_fds(VADRMPRIMESurfaceDescriptor const& desc) {
  for (std::uint32_t i = 0; i < desc.num_objects; ++i) {
    if (desc.objects[i].fd >= 0) {
      close(desc.objects[i].fd);
    }
  }
}

}  // namespace

bool DmaBufEglTexture::initialize() {
  glGenTextures(1, &gl_texture_);
  glBindTexture(GL_TEXTURE_2D, gl_texture_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);
  return true;
}

std::uint32_t DmaBufEglTexture::texture_target() const noexcept {
  return GL_TEXTURE_2D;
}

bool DmaBufEglTexture::update(video::DecodedFrame& frame) {
  auto const* handle = std::get_if<video::VaapiFrameHandle>(&frame.hardware_handle);
  if (handle == nullptr || handle->display == nullptr) {
    GG_ERROR("DmaBufEglTexture received non-VAAPI frame");
    return false;
  }

  VADRMPRIMESurfaceDescriptor desc{};
  VAStatus const status = vaExportSurfaceHandle(
      static_cast<VADisplay>(handle->display),
      handle->surface_id,
      VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
      VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_SEPARATE_LAYERS,
      &desc);
  if (status != VA_STATUS_SUCCESS) {
    GG_ERROR("vaExportSurfaceHandle failed: {}", vaErrorStr(status));
    return false;
  }

  auto close_guard = [&] { close_exported_fds(desc); };
  EGLDisplay display = eglGetCurrentDisplay();
  if (display == EGL_NO_DISPLAY || desc.num_layers == 0 || desc.layers[0].num_planes == 0) {
    close_guard();
    return false;
  }

  std::array<EGLint, 64> attrs{};
  std::size_t attr_count = 0;
  auto push_attr = [&](EGLint value) noexcept {
    attrs[attr_count++] = value;
  };
  push_attr(EGL_WIDTH);
  push_attr(frame.width);
  push_attr(EGL_HEIGHT);
  push_attr(frame.height);
  push_attr(EGL_LINUX_DRM_FOURCC_EXT);
  push_attr(static_cast<EGLint>(desc.fourcc));
  for (std::uint32_t i = 0; i < desc.layers[0].num_planes; ++i) {
    auto const& plane = desc.layers[0].object_index[i];
    auto const& object = desc.objects[plane];
    EGLint const fd_attr = EGL_DMA_BUF_PLANE0_FD_EXT + static_cast<EGLint>(i) * 3;
    EGLint const offset_attr = EGL_DMA_BUF_PLANE0_OFFSET_EXT + static_cast<EGLint>(i) * 3;
    EGLint const pitch_attr = EGL_DMA_BUF_PLANE0_PITCH_EXT + static_cast<EGLint>(i) * 3;
    push_attr(fd_attr);
    push_attr(object.fd);
    push_attr(offset_attr);
    push_attr(static_cast<EGLint>(desc.layers[0].offset[i]));
    push_attr(pitch_attr);
    push_attr(static_cast<EGLint>(desc.layers[0].pitch[i]));
  }
  push_attr(EGL_NONE);

  auto create_image = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
      eglGetProcAddress("eglCreateImageKHR"));
  auto destroy_image = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
      eglGetProcAddress("eglDestroyImageKHR"));
  auto image_target = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
      eglGetProcAddress("glEGLImageTargetTexture2DOES"));
  if (create_image == nullptr || destroy_image == nullptr || image_target == nullptr) {
    close_guard();
    return false;
  }

  if (egl_image_ != nullptr) {
    destroy_image(display, static_cast<EGLImageKHR>(egl_image_));
    egl_image_ = nullptr;
  }

  EGLImageKHR image = create_image(display, EGL_NO_CONTEXT,
                                   EGL_LINUX_DMA_BUF_EXT, nullptr, attrs.data());
  close_guard();
  if (image == EGL_NO_IMAGE_KHR) {
    GG_ERROR("eglCreateImageKHR failed for VAAPI DMA-BUF");
    return false;
  }

  glBindTexture(GL_TEXTURE_2D, gl_texture_);
  image_target(GL_TEXTURE_2D, image);
  glBindTexture(GL_TEXTURE_2D, 0);

  egl_image_ = image;
  owner_ = handle->owner;
  width_ = frame.width;
  height_ = frame.height;
  last_update_ = base::now();
  return true;
}

void DmaBufEglTexture::shutdown() {
  auto destroy_image = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
      eglGetProcAddress("eglDestroyImageKHR"));
  EGLDisplay display = eglGetCurrentDisplay();
  if (egl_image_ != nullptr && destroy_image != nullptr && display != EGL_NO_DISPLAY) {
    destroy_image(display, static_cast<EGLImageKHR>(egl_image_));
    egl_image_ = nullptr;
  }
  if (gl_texture_ != 0) {
    glDeleteTextures(1, &gl_texture_);
    gl_texture_ = 0;
  }
  owner_.reset();
  width_ = 0;
  height_ = 0;
  last_update_ = {};
}

}  // namespace gargoyle::render
