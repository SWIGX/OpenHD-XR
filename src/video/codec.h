#pragma once

// Codec identifier shared across the video pipeline.
//
// Lives in its own header so the CLI layer (app/cli.h) can pull it in
// without dragging chrono / vector / FFmpeg includes through every TU.

#include <expected>
#include <string_view>

namespace gargoyle::video {

enum class Codec {
  H264,
  H265,
};

inline constexpr std::string_view to_string(Codec c) noexcept {
  switch (c) {
    case Codec::H264: return "h264";
    case Codec::H265: return "h265";
  }
  return "unknown";
}

inline constexpr std::string_view kCodecParseErr = "expected h264 or h265";

inline std::expected<Codec, std::string_view> parse_codec(std::string_view s) noexcept {
  if (s == "h264") return Codec::H264;
  if (s == "h265") return Codec::H265;
  return std::unexpected(kCodecParseErr);
}

}  // namespace gargoyle::video
