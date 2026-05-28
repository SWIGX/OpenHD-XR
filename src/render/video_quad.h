#pragma once

#include <cstdint>

namespace gargoyle::render {

class VideoQuad {
 public:
  bool initialize();
  void draw(std::uint32_t texture_target,
            std::uint32_t texture_id,
            int viewport_w,
            int viewport_h,
            int video_w,
            int video_h,
            bool flip_y);
  void draw_rect(std::uint32_t texture_target,
                 std::uint32_t texture_id,
                 int viewport_w,
                 int viewport_h,
                 int rect_x,
                 int rect_y,
                 int rect_w,
                 int rect_h,
                 bool flip_y);
  void draw_equirect_rect(std::uint32_t texture_target,
                          std::uint32_t texture_id,
                          int viewport_w,
                          int viewport_h,
                          int rect_x,
                          int rect_y,
                          int rect_w,
                          int rect_h,
                          float horizontal_fov,
                          float vertical_fov,
                          bool flip_y);
  void draw_waiting(int viewport_w, int viewport_h);
  void shutdown();

 private:
  std::uint32_t program_ = 0;
  std::uint32_t vao_ = 0;
  std::uint32_t vbo_ = 0;
};

}  // namespace gargoyle::render
