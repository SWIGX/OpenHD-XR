#pragma once

#include <glad/gl.h>

#include <array>
#include <cstdint>

namespace gargoyle::render {

class GlGpuTimerRing {
 public:
  [[nodiscard]] bool begin() noexcept {
    auto& sample = samples_[index_ % samples_.size()];
    poll(sample);
    if (sample.pending) {
      return false;
    }
    if (sample.query == 0) {
      glGenQueries(1, &sample.query);
      if (sample.query == 0) {
        return false;
      }
    }
    glBeginQuery(GL_TIME_ELAPSED, sample.query);
    sample.pending = true;
    return true;
  }

  void end(bool active) noexcept {
    if (!active) {
      return;
    }
    glEndQuery(GL_TIME_ELAPSED);
    ++index_;
  }

  [[nodiscard]] double last_ms() const noexcept {
    return last_ms_;
  }

  void shutdown() noexcept {
    for (auto& sample : samples_) {
      if (sample.query != 0) {
        GLuint q = sample.query;
        glDeleteQueries(1, &q);
      }
      sample = {};
    }
    index_ = 0;
    last_ms_ = 0.0;
  }

 private:
  struct Sample {
    GLuint query = 0;
    bool pending = false;
  };

  void poll(Sample& sample) noexcept {
    if (!sample.pending || sample.query == 0) {
      return;
    }
    GLint available = GL_FALSE;
    glGetQueryObjectiv(sample.query, GL_QUERY_RESULT_AVAILABLE, &available);
    if (available != GL_TRUE) {
      return;
    }
    GLuint64 ns = 0;
    glGetQueryObjectui64v(sample.query, GL_QUERY_RESULT, &ns);
    sample.pending = false;
    last_ms_ = static_cast<double>(ns) / 1'000'000.0;
  }

  std::array<Sample, 4> samples_{};
  std::uint32_t index_ = 0;
  double last_ms_ = 0.0;
};

}  // namespace gargoyle::render
