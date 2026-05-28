#include "hud/hud_renderer.h"

#include <glad/gl.h>

#include <algorithm>
#include <array>

#include "base/log.h"

namespace gargoyle::hud {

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
uniform sampler2D u_hud;
in vec2 v_uv;
out vec4 out_color;
void main() {
  out_color = texture(u_hud, v_uv);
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
    GG_ERROR("hud shader compile failed: {}", log.data());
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
    GG_ERROR("hud shader link failed: {}", log.data());
    glDeleteProgram(program);
    return 0;
  }
  return program;
}

std::array<float, 24> quad_vertices(float left, float right, float bottom, float top) {
  return {
      left, bottom, 0.0f, 1.0f, right, bottom, 1.0f, 1.0f, right, top, 1.0f, 0.0f,
      left, bottom, 0.0f, 1.0f, right, top,    1.0f, 0.0f, left,  top, 0.0f, 0.0f,
  };
}

}  // namespace

bool HudRenderer::initialize(int width, int height) {
  if (!canvas_.reset(width, height)) {
    return false;
  }

  auto const vs = compile_shader(GL_VERTEX_SHADER, kVertexShader);
  auto const fs = compile_shader(GL_FRAGMENT_SHADER, kFragmentShader);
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

  glGenTextures(1, &texture_);
  glBindTexture(GL_TEXTURE_2D, texture_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D,
               0,
               GL_RGBA8,
               canvas_.width(),
               canvas_.height(),
               0,
               GL_RGBA,
               GL_UNSIGNED_BYTE,
               canvas_.pixels().data());
  glBindTexture(GL_TEXTURE_2D, 0);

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

  glUseProgram(program_);
  glUniform1i(glGetUniformLocation(program_, "u_hud"), 0);
  glUseProgram(0);
  return true;
}

void HudRenderer::run_panels(HudState const& state, HudConfig const& config) {
  visible_ = false;
  canvas_.clear();

  if (config.metrics.visible) {
    int constexpr panel_h = MetricsPanel::kPanelHeight;
    int const y = (canvas_.height() - panel_h) / 2;
    PanelRegion region{0, y, canvas_.width(), panel_h};
    metrics_panel_.render(canvas_, region, state);
    visible_ = true;
  }
  if (visible_) {
    ++canvas_revision_;
  }
}

void HudRenderer::upload_to_gl() {
  if (texture_ == 0 || canvas_revision_ == uploaded_revision_) {
    return;
  }
  glBindTexture(GL_TEXTURE_2D, texture_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(
      GL_TEXTURE_2D, 0, 0, 0, canvas_.width(), canvas_.height(), GL_RGBA, GL_UNSIGNED_BYTE, canvas_.pixels().data());
  glBindTexture(GL_TEXTURE_2D, 0);
  uploaded_revision_ = canvas_revision_;
}

void HudRenderer::update(HudState const& state, HudConfig const& config) {
  run_panels(state, config);
  upload_to_gl();
}

void HudRenderer::draw(int viewport_w, int viewport_h) {
  if (!visible_ || program_ == 0 || texture_ == 0 || vao_ == 0 || viewport_w <= 0 || viewport_h <= 0) {
    return;
  }

  float const margin = 12.0f;
  float const max_w = std::max(0.0f, static_cast<float>(viewport_w) - margin * 2.0f);
  float const draw_w = std::min(static_cast<float>(canvas_.width()), max_w);
  float const draw_h = draw_w * static_cast<float>(canvas_.height()) / static_cast<float>(canvas_.width());
  float const left = -1.0f + 2.0f * margin / static_cast<float>(viewport_w);
  float const right = left + 2.0f * draw_w / static_cast<float>(viewport_w);
  float const top = 1.0f - 2.0f * margin / static_cast<float>(viewport_h);
  float const bottom = top - 2.0f * draw_h / static_cast<float>(viewport_h);
  auto vertices = quad_vertices(left, right, bottom, top);

  GLboolean const culling = glIsEnabled(GL_CULL_FACE);
  GLboolean const depth_test = glIsEnabled(GL_DEPTH_TEST);
  GLboolean const blend = glIsEnabled(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  glUseProgram(program_);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture_);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * vertices.size(), vertices.data());
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glUseProgram(0);

  if (culling)
    glEnable(GL_CULL_FACE);
  if (depth_test)
    glEnable(GL_DEPTH_TEST);
  if (!blend)
    glDisable(GL_BLEND);
}

void HudRenderer::shutdown() noexcept {
  if (texture_ != 0) {
    glDeleteTextures(1, &texture_);
    texture_ = 0;
  }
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
  visible_ = false;
  canvas_.reset(0, 0);
}

}  // namespace gargoyle::hud
