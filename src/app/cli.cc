#include "app/cli.h"

#include <charconv>

#include "base/log.h"

namespace gargoyle::app {

namespace {

std::expected<std::string_view, std::string_view> next_arg(int argc,
                                                           char** argv,
                                                           int& cursor,
                                                           std::string_view missing_value_error) {
  if (cursor >= argc) {
    return std::unexpected(missing_value_error);
  }
  return std::string_view{argv[cursor++]};
}

std::expected<int, std::string_view> parse_non_negative_int(std::string_view text,
                                                            std::string_view invalid_value_error) {
  int value = 0;
  auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (ec != std::errc{} || ptr != text.data() + text.size() || value < 0) {
    return std::unexpected(invalid_value_error);
  }
  return value;
}

std::expected<video::Codec, std::string_view> parse_video_codec_arg(std::string_view text) {
  auto r = video::parse_codec(text);
  if (!r.has_value()) {
    return std::unexpected(kCliErrInvalidVideoCodecValue);
  }
  return *r;
}

}  // namespace

std::string_view help_text() {
  return "gargoyle [options]\n"
         "  --flatmode           render into an SDL window instead of VR\n"
         "  --quit-after SECS    exit after N seconds (0 = run until closed)\n"
         "  --video-codec CODEC  h264 or h265 (default: h264)\n"
         "  --force-config       forces overwrite of gargoyle.toml with defaults\n"
         "  --help               show this message\n";
}

std::expected<ParsedCli, int> parse_cli(int argc, char** argv) {
  ParsedCli out{};
  int cursor = 1;
  bool print_help = false;

  auto handle_error = [&](std::string_view err) {
    GG_ERROR("{}", err);
    GG_INFO("\n{}", help_text());
    return std::unexpected(2);
  };

  while (cursor < argc) {
    std::string_view const arg = argv[cursor++];

    if (arg == "--flatmode") {
      out.flatmode = true;
      continue;
    }

    if (arg == "--force-config") {
      out.force_config_creation = true;
      continue;
    }

    if (arg == "--help" || arg == "-h") {
      print_help = true;
      continue;
    }

    if (arg == "--quit-after") {
      auto payload = next_arg(argc, argv, cursor, kCliErrMissingQuitAfterValue);
      if (!payload)
        return handle_error(payload.error());

      auto parsed = parse_non_negative_int(*payload, kCliErrInvalidQuitAfterValue);
      if (!parsed)
        return handle_error(parsed.error());

      out.quit_after_sec = *parsed;
      continue;
    }

    if (arg == "--video-codec") {
      auto payload = next_arg(argc, argv, cursor, kCliErrMissingVideoCodecValue);
      if (!payload)
        return handle_error(payload.error());

      auto parsed = parse_video_codec_arg(*payload);
      if (!parsed)
        return handle_error(parsed.error());

      out.video_codec = *parsed;
      out.video_codec_set = true;
      continue;
    }

    return handle_error(kCliErrUnknownArgument);
  }

  if (print_help) {
    GG_INFO("\n{}", help_text());
    return std::unexpected(0);
  }

  return out;
}

}  // namespace gargoyle::app
