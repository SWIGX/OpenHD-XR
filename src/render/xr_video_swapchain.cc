#include "render/xr_video_swapchain.h"

#include <glad/gl.h>

#include "base/log.h"
#include "render/xr_check.h"

namespace gargoyle::render {

bool XrVideoSwapchain::create(XrInstance instance, XrSession session, int64_t color_format, int width, int height) {
  return create(instance,
                session,
                color_format,
                XrVideoSwapchainLayout{
                    .source_width = width,
                    .source_height = height,
                    .output_width = width,
                    .output_height = height,
                    .source_rect_x = 0,
                    .source_rect_y = 0,
                    .source_rect_width = width,
                    .source_rect_height = height,
                });
}

bool XrVideoSwapchain::create(
    XrInstance instance, XrSession session, int64_t color_format, XrVideoSwapchainLayout layout) {
  destroy();
  instance_ = instance;
  source_width_ = layout.source_width;
  source_height_ = layout.source_height;
  width_ = layout.output_width;
  height_ = layout.output_height;
  source_rect_x_ = layout.source_rect_x;
  source_rect_y_ = layout.source_rect_y;
  source_rect_width_ = layout.source_rect_width;
  source_rect_height_ = layout.source_rect_height;
  source_horizontal_fov_ = layout.source_horizontal_fov;
  source_vertical_fov_ = layout.source_vertical_fov;

  auto fail = [&] {
    destroy();
    return false;
  };

  if (!texture_.initialize()) {
    return fail();
  }
  if (!quad_.initialize()) {
    return fail();
  }

  XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
  ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
  ci.format = color_format;
  ci.sampleCount = 1;
  ci.width = static_cast<std::uint32_t>(width_);
  ci.height = static_cast<std::uint32_t>(height_);
  ci.faceCount = 1;
  ci.arraySize = 1;
  ci.mipCount = 1;
  if (XrResult const r = xrCreateSwapchain(session, &ci, &swapchain_); XR_FAILED(r)) {
    char buf[XR_MAX_RESULT_STRING_SIZE]{};
    GG_ERROR("xrCreateSwapchain failed: {}", xr_result_str(instance_, r, buf));
    return fail();
  }

  std::uint32_t img_count = 0;
  if (XrResult const r = xrEnumerateSwapchainImages(swapchain_, 0, &img_count, nullptr); XR_FAILED(r)) {
    char buf[XR_MAX_RESULT_STRING_SIZE]{};
    GG_ERROR("xrEnumerateSwapchainImages failed: {}", xr_result_str(instance_, r, buf));
    return fail();
  }
  if (img_count == 0) {
    GG_ERROR("video swapchain reported zero images");
    return fail();
  }
  images_.assign(img_count, XrSwapchainImageOpenGLKHR{XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR});
  if (XrResult const r = xrEnumerateSwapchainImages(
          swapchain_, img_count, &img_count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images_.data()));
      XR_FAILED(r)) {
    char buf[XR_MAX_RESULT_STRING_SIZE]{};
    GG_ERROR("xrEnumerateSwapchainImages failed: {}", xr_result_str(instance_, r, buf));
    return fail();
  }

  fbos_.resize(img_count, 0);
  glGenFramebuffers(static_cast<GLsizei>(img_count), fbos_.data());
  for (std::uint32_t i = 0; i < img_count; ++i) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbos_[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, images_[i].image, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
      GG_ERROR("video swapchain FBO incomplete for image {} (0x{:x})", i, status);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      return fail();
    }
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
}

bool XrVideoSwapchain::update(video::DecodedFrame& frame, std::array<float, 4> const& clear_color) {
  if (swapchain_ == XR_NULL_HANDLE) {
    return false;
  }
  if (!texture_.update(frame)) {
    return false;
  }

  std::uint32_t image_index = 0;
  XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
  XR_CHECK(instance_, xrAcquireSwapchainImage(swapchain_, &ai, &image_index));

  XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
  wi.timeout = 5000000;
  XrResult const wait_r = xrWaitSwapchainImage(swapchain_, &wi);
  if (wait_r == XR_TIMEOUT_EXPIRED) {
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    (void)xrReleaseSwapchainImage(swapchain_, &ri);
    return false;
  }
  if (XR_FAILED(wait_r)) {
    XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    (void)xrReleaseSwapchainImage(swapchain_, &ri);
    return false;
  }

  glBindFramebuffer(GL_FRAMEBUFFER, fbos_[image_index]);
  glViewport(0, 0, width_, height_);
  glClearColor(clear_color[0], clear_color[1], clear_color[2], clear_color[3]);
  glClear(GL_COLOR_BUFFER_BIT);
  if (texture_.lock()) {
    bool const gl_timer_active = gl_timer_.begin();
    if (source_horizontal_fov_ > 0.0f && source_vertical_fov_ > 0.0f) {
      quad_.draw_equirect_rect(texture_.texture_target(),
                               texture_.texture_id(),
                               width_,
                               height_,
                               source_rect_x_,
                               source_rect_y_,
                               source_rect_width_,
                               source_rect_height_,
                               source_horizontal_fov_,
                               source_vertical_fov_,
                               texture_.flip_y());
    } else if (source_rect_width_ == width_ && source_rect_height_ == height_) {
      quad_.draw(texture_.texture_target(),
                 texture_.texture_id(),
                 width_,
                 height_,
                 texture_.width(),
                 texture_.height(),
                 texture_.flip_y());
    } else {
      quad_.draw_rect(texture_.texture_target(),
                      texture_.texture_id(),
                      width_,
                      height_,
                      source_rect_x_,
                      source_rect_y_,
                      source_rect_width_,
                      source_rect_height_,
                      texture_.flip_y());
    }
    gl_timer_.end(gl_timer_active);
    texture_.unlock();
  } else {
    // Lock failure: draw the waiting surface so the headset doesn't
    // show a stale (or never-set) framebuffer for this view.
    quad_.draw_waiting(width_, height_);
  }

  XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
  XR_CHECK(instance_, xrReleaseSwapchainImage(swapchain_, &ri));
  return true;
}

void XrVideoSwapchain::destroy() {
  if (!fbos_.empty()) {
    glDeleteFramebuffers(static_cast<GLsizei>(fbos_.size()), fbos_.data());
    fbos_.clear();
  }
  quad_.shutdown();
  gl_timer_.shutdown();
  texture_.shutdown();
  if (swapchain_ != XR_NULL_HANDLE) {
    xrDestroySwapchain(swapchain_);
    swapchain_ = XR_NULL_HANDLE;
  }
  images_.clear();
  width_ = 0;
  height_ = 0;
  source_width_ = 0;
  source_height_ = 0;
  source_rect_x_ = 0;
  source_rect_y_ = 0;
  source_rect_width_ = 0;
  source_rect_height_ = 0;
  source_horizontal_fov_ = 0.0f;
  source_vertical_fov_ = 0.0f;
}

}  // namespace gargoyle::render
