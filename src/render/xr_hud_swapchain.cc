#include "render/xr_hud_swapchain.h"

#include <glad/gl.h>

#include <array>

#include "base/log.h"
#include "render/xr_check.h"

namespace gargoyle::render {

namespace {

constexpr char kVertexShader[] = R"glsl(
#version 460 core
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
out vec2 v_uv;
void main() {
  v_uv = a_uv;
  gl_Position = vec4(a_pos, 0.0, 1.0);
}
)glsl";

constexpr char kFragmentShader[] = R"glsl(
#version 460 core
uniform sampler2D u_src;
in vec2 v_uv;
out vec4 out_color;
void main() {
  out_color = texture(u_src, v_uv);
}
)glsl";

std::uint32_t compile_shader(GLenum type, char const* source) {
  GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (ok != GL_TRUE) {
    std::array<char, 1024> log{};
    glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
    GG_ERROR("xr_hud_swapchain shader compile failed: {}", log.data());
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

std::uint32_t link_program(std::uint32_t vs, std::uint32_t fs) {
  GLuint program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  GLint ok = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (ok != GL_TRUE) {
    std::array<char, 1024> log{};
    glGetProgramInfoLog(program, static_cast<GLsizei>(log.size()), nullptr, log.data());
    GG_ERROR("xr_hud_swapchain shader link failed: {}", log.data());
    glDeleteProgram(program);
    return 0;
  }
  return program;
}

}  // namespace

bool XrHudSwapchain::create(XrInstance instance, XrSession session, int64_t color_format, int width, int height) {
  if (width <= 0 || height <= 0) {
    return false;
  }
  instance_ = instance;
  width_ = width;
  height_ = height;

  XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
  ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
  ci.format = color_format;
  ci.sampleCount = 1;
  ci.width = static_cast<std::uint32_t>(width);
  ci.height = static_cast<std::uint32_t>(height);
  ci.faceCount = 1;
  ci.arraySize = 1;
  ci.mipCount = 1;
  XR_CHECK(instance_, xrCreateSwapchain(session, &ci, &swapchain_));

  std::uint32_t img_count = 0;
  XR_CHECK(instance_, xrEnumerateSwapchainImages(swapchain_, 0, &img_count, nullptr));
  if (img_count == 0) {
    GG_ERROR("xr_hud_swapchain: runtime reported zero images");
    return false;
  }
  images_.assign(img_count, XrSwapchainImageOpenGLKHR{XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR});
  XR_CHECK(instance_,
           xrEnumerateSwapchainImages(
               swapchain_, img_count, &img_count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images_.data())));

  fbos_.assign(img_count, 0U);
  glGenFramebuffers(static_cast<GLsizei>(img_count), fbos_.data());
  for (std::uint32_t i = 0; i < img_count; ++i) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbos_[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, images_[i].image, 0);
    if (auto status = glCheckFramebufferStatus(GL_FRAMEBUFFER); status != GL_FRAMEBUFFER_COMPLETE) {
      GG_ERROR("xr_hud_swapchain: FBO incomplete (image {}, 0x{:x})", i, status);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      return false;
    }
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);

  glGenTextures(1, &source_texture_);
  glBindTexture(GL_TEXTURE_2D, source_texture_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width_, height_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glBindTexture(GL_TEXTURE_2D, 0);

  return ensure_blit_pipeline();
}

bool XrHudSwapchain::ensure_blit_pipeline() {
  auto vs = compile_shader(GL_VERTEX_SHADER, kVertexShader);
  auto fs = compile_shader(GL_FRAGMENT_SHADER, kFragmentShader);
  if (vs == 0 || fs == 0) {
    if (vs != 0)
      glDeleteShader(vs);
    if (fs != 0)
      glDeleteShader(fs);
    return false;
  }
  blit_program_ = link_program(vs, fs);
  glDeleteShader(vs);
  glDeleteShader(fs);
  if (blit_program_ == 0) {
    return false;
  }

  std::array<float, 24> vertices{
      -1.0f, -1.0f, 0.0f, 1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 1.0f,  1.0f, 1.0f, 0.0f,
      -1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 1.0f,  1.0f, 0.0f, -1.0f, 1.0f, 0.0f, 0.0f,
  };
  glGenVertexArrays(1, &blit_vao_);
  glGenBuffers(1, &blit_vbo_);
  glBindVertexArray(blit_vao_);
  glBindBuffer(GL_ARRAY_BUFFER, blit_vbo_);
  glBufferData(GL_ARRAY_BUFFER, sizeof(float) * vertices.size(), vertices.data(), GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
  glBindVertexArray(0);

  glUseProgram(blit_program_);
  glUniform1i(glGetUniformLocation(blit_program_, "u_src"), 0);
  glUseProgram(0);
  return true;
}

bool XrHudSwapchain::update(std::span<std::uint8_t const> pixels, int pixels_width, int pixels_height) {
  if (swapchain_ == XR_NULL_HANDLE) {
    return false;
  }
  if (pixels_width != width_ || pixels_height != height_) {
    GG_ERROR("xr_hud_swapchain: pixel size {}x{} does not match swapchain {}x{}",
             pixels_width,
             pixels_height,
             width_,
             height_);
    return false;
  }

  std::uint32_t img_index = 0;
  XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
  if (auto r = xrAcquireSwapchainImage(swapchain_, &ai, &img_index); XR_FAILED(r)) {
    char buf[XR_MAX_RESULT_STRING_SIZE]{};
    GG_ERROR("xr_hud_swapchain: xrAcquireSwapchainImage failed: {}", xr_result_str(instance_, r, buf));
    return false;
  }

  XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
  wi.timeout = XR_INFINITE_DURATION;
  if (auto r = xrWaitSwapchainImage(swapchain_, &wi); XR_FAILED(r)) {
    char buf[XR_MAX_RESULT_STRING_SIZE]{};
    GG_ERROR("xr_hud_swapchain: xrWaitSwapchainImage failed: {}", xr_result_str(instance_, r, buf));
    return false;
  }

  // Upload HUD pixels.
  glBindTexture(GL_TEXTURE_2D, source_texture_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  glBindTexture(GL_TEXTURE_2D, 0);

  // Blit into the XR image's FBO.
  glBindFramebuffer(GL_FRAMEBUFFER, fbos_[img_index]);
  glViewport(0, 0, width_, height_);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  glUseProgram(blit_program_);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, source_texture_);
  glBindVertexArray(blit_vao_);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glUseProgram(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);

  XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
  if (auto r = xrReleaseSwapchainImage(swapchain_, &ri); XR_FAILED(r)) {
    char buf[XR_MAX_RESULT_STRING_SIZE]{};
    GG_ERROR("xr_hud_swapchain: xrReleaseSwapchainImage failed: {}", xr_result_str(instance_, r, buf));
    return false;
  }
  return true;
}

void XrHudSwapchain::destroy_blit_pipeline() {
  if (blit_vbo_ != 0) {
    glDeleteBuffers(1, &blit_vbo_);
    blit_vbo_ = 0;
  }
  if (blit_vao_ != 0) {
    glDeleteVertexArrays(1, &blit_vao_);
    blit_vao_ = 0;
  }
  if (blit_program_ != 0) {
    glDeleteProgram(blit_program_);
    blit_program_ = 0;
  }
}

void XrHudSwapchain::destroy() {
  if (!fbos_.empty()) {
    glDeleteFramebuffers(static_cast<GLsizei>(fbos_.size()), fbos_.data());
    fbos_.clear();
  }
  if (source_texture_ != 0) {
    glDeleteTextures(1, &source_texture_);
    source_texture_ = 0;
  }
  destroy_blit_pipeline();
  if (swapchain_ != XR_NULL_HANDLE) {
    xrDestroySwapchain(swapchain_);
    swapchain_ = XR_NULL_HANDLE;
  }
  images_.clear();
  width_ = 0;
  height_ = 0;
  instance_ = XR_NULL_HANDLE;
}

}  // namespace gargoyle::render
