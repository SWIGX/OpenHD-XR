#pragma once

// A renderer-agnostic 2D pixel surface that HUD panels draw into. Owned
// by HudRenderer; panels never touch GL directly. The canvas is RGBA8
// in row-major order with origin at the top-left.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace gargoyle::hud {

struct Point {
  int x = 0;
  int y = 0;
};

struct Rect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

struct Rgba {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 255;
};

class Canvas {
 public:
  bool reset(int width, int height);

  [[nodiscard]] int width() const noexcept {
    return width_;
  }

  [[nodiscard]] int height() const noexcept {
    return height_;
  }

  [[nodiscard]] std::span<std::uint8_t const> pixels() const noexcept {
    return {pixels_.data(), pixels_.size()};
  }

  [[nodiscard]] std::vector<std::uint8_t>& pixels_mut() noexcept {
    return pixels_;
  }

  void clear() noexcept;

  void fill_rect(Rect const& rect, Rgba color) noexcept;

  // Draws ASCII text at pt using the built-in 5x7 bitmap glyph atlas.
  // Stops when the next glyph would cross the right edge minus 8px.
  void draw_text(Point pt, std::string_view text, Rgba color = {224, 246, 255, 255}, int scale = 2) noexcept;

 private:
  int width_ = 0;
  int height_ = 0;
  std::vector<std::uint8_t> pixels_;
};

}  // namespace gargoyle::hud
