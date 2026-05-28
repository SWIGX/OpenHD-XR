#pragma once

#include "video/codec.h"

#include <expected>
#include <optional>
#include <string_view>

namespace gargoyle::app {

struct ParsedCli {
    bool flatmode = false;          // --flatmode: use FlatRenderer instead of XrRenderer
    int quit_after_sec = 0;         // --quit-after N: 0 means run until closed by user
    video::Codec video_codec = video::Codec::H264; // --video-codec h264|h265
    bool video_codec_set = false;   // whether the video codec was explicitly set via CLI
    bool force_config_creation = false;
};

inline constexpr std::string_view kCliErrMissingQuitAfterValue =
    "--quit-after requires an integer argument";
inline constexpr std::string_view kCliErrInvalidQuitAfterValue =
    "invalid value for --quit-after";
inline constexpr std::string_view kCliErrMissingVideoCodecValue =
    "--video-codec requires h264 or h265";
inline constexpr std::string_view kCliErrInvalidVideoCodecValue =
    "invalid value for --video-codec";
inline constexpr std::string_view kCliErrUnknownArgument = "unknown argument";

// Parses the CLI arguments. If the command line is invalid or --help is requested,
// this function handles printing the necessary messages to the screen and returns
// an unexpected value containing the exit code that main should return.
std::expected<ParsedCli, int> parse_cli(int argc, char** argv);

std::string_view help_text();

}  // namespace gargoyle::app
