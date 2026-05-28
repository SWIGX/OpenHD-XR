#include "render/video_quad.h"

#include <glad/gl.h>

#include <algorithm>
#include <array>

#include "base/log.h"

namespace gargoyle::render {

namespace {

// u_flip_v selects the V-coordinate convention at draw time. The renderer
// passes 1 when sampling a top-down texture (D3D11 interop), 0 when
// sampling a bottom-up texture (EGL/dmabuf). Keeping the choice on a
// uniform, not in the shader code, lets one shader serve both platforms.
static constexpr char kVertexShader[] = R"glsl(
#version 460 core
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
uniform int u_flip_v;
out vec2 v_uv;
void main() {
  v_uv = a_uv;
  gl_Position = vec4(a_pos, 0.0, 1.0);
}
)glsl";

static constexpr char kFragmentShader[] = R"glsl(
#version 460 core
uniform sampler2D u_video;
uniform bool u_waiting;
uniform int u_flip_v;
uniform int u_projection_mode;
uniform vec2 u_source_fov;
in vec2 v_uv;
out vec4 out_color;
void main() {
  if (u_waiting) {
    float stripe = step(0.5, fract((v_uv.x + v_uv.y) * 16.0));
    vec3 a = vec3(0.04, 0.07, 0.10);
    vec3 b = vec3(0.10, 0.14, 0.18);
    out_color = vec4(mix(a, b, stripe), 1.0);
    return;
  }

  vec2 uv = v_uv;
  if (u_projection_mode == 1) {
    // The source is a finite equirectangular patch, not a rectilinear
    // projection to undo. Keeping v_uv linear makes texture rows/columns lie
    // on sphere latitude/longitude curves in the compositor.
    uv = v_uv;
  }

  uv.y = mix(uv.y, 1.0 - uv.y, float(u_flip_v));
  out_color = texture(u_video, uv);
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
    GG_ERROR("video shader compile failed: {}", log.data());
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
    GG_ERROR("video shader link failed: {}", log.data());
    glDeleteProgram(program);
    return 0;
  }
  return program;
}

std::array<float, 24> quad_vertices(float left, float right, float bottom, float top) {
  return {
      left, bottom, 0.0f, 0.0f, right, bottom, 1.0f, 0.0f, right, top, 1.0f, 1.0f,
      left, bottom, 0.0f, 0.0f, right, top,    1.0f, 1.0f, left,  top, 0.0f, 1.0f,
  };
}

std::array<float, 24> quad_vertices_for_rect(int viewport_w, int viewport_h, int x, int y, int w, int h) {
  float const left = -1.0f + (2.0f * static_cast<float>(x) / static_cast<float>(viewport_w));
  float const right = -1.0f + (2.0f * static_cast<float>(x + w) / static_cast<float>(viewport_w));
  float const bottom = -1.0f + (2.0f * static_cast<float>(y) / static_cast<float>(viewport_h));
  float const top = -1.0f + (2.0f * static_cast<float>(y + h) / static_cast<float>(viewport_h));
  return quad_vertices(left, right, bottom, top);
}

}  // namespace

bool VideoQuad::initialize() {
  auto vs = compile_shader(GL_VERTEX_SHADER, kVertexShader);
  auto fs = compile_shader(GL_FRAGMENT_SHADER, kFragmentShader);
  if (vs == 0 || fs == 0) {
    if (vs != 0)
      glDeleteShader(vs);
    if (fs != 0)
      glDeleteShader(fs);
    return false;
  }
  program_ = link_program(vs, fs);
  glDeleteShader(vs);
  glDeleteShader(fs);
  if (program_ == 0) {
    return false;
  }

  glGenVertexArrays(1, &vao_);
  glGenBuffers(1, &vbo_);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  auto vertices = quad_vertices(-1.0f, 1.0f, -1.0f, 1.0f);
  glBufferData(GL_ARRAY_BUFFER, sizeof(float) * vertices.size(), vertices.data(), GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
  glBindVertexArray(0);

  // Set u_video sampler binding once. Per-draw rebinding is unnecessary
  // because the program retains the uniform value across invocations.
  glUseProgram(program_);
  glUniform1i(glGetUniformLocation(program_, "u_video"), 0);
  glUniform1i(glGetUniformLocation(program_, "u_projection_mode"), 0);
  glUniform2f(glGetUniformLocation(program_, "u_source_fov"), 1.0f, 1.0f);
  glUseProgram(0);
  return true;
}

void VideoQuad::draw(std::uint32_t texture_target,
                     std::uint32_t texture_id,
                     int viewport_w,
                     int viewport_h,
                     int video_w,
                     int video_h,
                     bool flip_y) {
  if (program_ == 0 || vao_ == 0 || vbo_ == 0 || viewport_w <= 0 || viewport_h <= 0 || video_w <= 0 || video_h <= 0) {
    return;
  }

  // TODO: figure out whether the below statement is true or not
  // OpenXR runtimes leave GL state in surprising places between frames.
  // Save/restore is cheap insurance against that without coupling the
  // renderer to a specific runtime's quirks.
  GLboolean const culling = glIsEnabled(GL_CULL_FACE);
  GLboolean const depth_test = glIsEnabled(GL_DEPTH_TEST);
  GLboolean const blend = glIsEnabled(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);

  float target_w = 2.0f;
  float target_h = 2.0f;
  float const viewport_aspect = static_cast<float>(viewport_w) / static_cast<float>(viewport_h);
  float const video_aspect = static_cast<float>(video_w) / static_cast<float>(video_h);
  if (video_aspect > viewport_aspect) {
    target_h = 2.0f * viewport_aspect / video_aspect;
  } else {
    target_w = 2.0f * video_aspect / viewport_aspect;
  }

  float const left = -target_w * 0.5f;
  float const right = target_w * 0.5f;
  float const bottom = -target_h * 0.5f;
  float const top = target_h * 0.5f;
  auto vertices = quad_vertices(left, right, bottom, top);

  glUseProgram(program_);
  glUniform1i(glGetUniformLocation(program_, "u_waiting"), GL_FALSE);
  glUniform1i(glGetUniformLocation(program_, "u_flip_v"), flip_y ? 1 : 0);
  glUniform1i(glGetUniformLocation(program_, "u_projection_mode"), 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(texture_target, texture_id);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * vertices.size(), vertices.data());
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindTexture(texture_target, 0);
  glUseProgram(0);

  if (culling)
    glEnable(GL_CULL_FACE);
  if (depth_test)
    glEnable(GL_DEPTH_TEST);
  if (blend)
    glEnable(GL_BLEND);
}

void VideoQuad::draw_rect(std::uint32_t texture_target,
                          std::uint32_t texture_id,
                          int viewport_w,
                          int viewport_h,
                          int rect_x,
                          int rect_y,
                          int rect_w,
                          int rect_h,
                          bool flip_y) {
  if (program_ == 0 || vao_ == 0 || vbo_ == 0 || viewport_w <= 0 || viewport_h <= 0 || rect_w <= 0 || rect_h <= 0) {
    return;
  }

  GLboolean const culling = glIsEnabled(GL_CULL_FACE);
  GLboolean const depth_test = glIsEnabled(GL_DEPTH_TEST);
  GLboolean const blend = glIsEnabled(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);

  auto vertices = quad_vertices_for_rect(viewport_w, viewport_h, rect_x, rect_y, rect_w, rect_h);

  glUseProgram(program_);
  glUniform1i(glGetUniformLocation(program_, "u_waiting"), GL_FALSE);
  glUniform1i(glGetUniformLocation(program_, "u_flip_v"), flip_y ? 1 : 0);
  glUniform1i(glGetUniformLocation(program_, "u_projection_mode"), 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(texture_target, texture_id);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * vertices.size(), vertices.data());
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindTexture(texture_target, 0);
  glUseProgram(0);

  if (culling)
    glEnable(GL_CULL_FACE);
  if (depth_test)
    glEnable(GL_DEPTH_TEST);
  if (blend)
    glEnable(GL_BLEND);
}

void VideoQuad::draw_equirect_rect(std::uint32_t texture_target,
                                   std::uint32_t texture_id,
                                   int viewport_w,
                                   int viewport_h,
                                   int rect_x,
                                   int rect_y,
                                   int rect_w,
                                   int rect_h,
                                   float horizontal_fov,
                                   float vertical_fov,
                                   bool flip_y) {
  if (program_ == 0 || vao_ == 0 || vbo_ == 0 || viewport_w <= 0 || viewport_h <= 0 || rect_w <= 0 ||
      rect_h <= 0 || horizontal_fov <= 0.0f || vertical_fov <= 0.0f) {
    return;
  }

  GLboolean const culling = glIsEnabled(GL_CULL_FACE);
  GLboolean const depth_test = glIsEnabled(GL_DEPTH_TEST);
  GLboolean const blend = glIsEnabled(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);

  auto vertices = quad_vertices_for_rect(viewport_w, viewport_h, rect_x, rect_y, rect_w, rect_h);

  glUseProgram(program_);
  glUniform1i(glGetUniformLocation(program_, "u_waiting"), GL_FALSE);
  glUniform1i(glGetUniformLocation(program_, "u_flip_v"), flip_y ? 1 : 0);
  glUniform1i(glGetUniformLocation(program_, "u_projection_mode"), 1);
  glUniform2f(glGetUniformLocation(program_, "u_source_fov"), horizontal_fov, vertical_fov);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(texture_target, texture_id);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * vertices.size(), vertices.data());
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindTexture(texture_target, 0);
  glUseProgram(0);

  if (culling)
    glEnable(GL_CULL_FACE);
  if (depth_test)
    glEnable(GL_DEPTH_TEST);
  if (blend)
    glEnable(GL_BLEND);
}

void VideoQuad::draw_waiting(int viewport_w, int viewport_h) {
  if (program_ == 0 || vao_ == 0 || vbo_ == 0 || viewport_w <= 0 || viewport_h <= 0) {
    return;
  }

  GLboolean const culling = glIsEnabled(GL_CULL_FACE);
  GLboolean const depth_test = glIsEnabled(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);

  auto vertices = quad_vertices(-1.0f, 1.0f, -1.0f, 1.0f);
  glUseProgram(program_);
  glUniform1i(glGetUniformLocation(program_, "u_waiting"), GL_TRUE);
  glUniform1i(glGetUniformLocation(program_, "u_flip_v"), 0);
  glUniform1i(glGetUniformLocation(program_, "u_projection_mode"), 0);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * vertices.size(), vertices.data());
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glUseProgram(0);

  if (culling)
    glEnable(GL_CULL_FACE);
  if (depth_test)
    glEnable(GL_DEPTH_TEST);
}

void VideoQuad::shutdown() {
  if (vbo_ != 0) {
    glDeleteBuffers(1, &vbo_);
    vbo_ = 0;
  }
  if (vao_ != 0) {
    glDeleteVertexArrays(1, &vao_);
    vao_ = 0;
  }
  if (program_ != 0) {
    glDeleteProgram(program_);
    program_ = 0;
  }
}

}  // namespace gargoyle::render
