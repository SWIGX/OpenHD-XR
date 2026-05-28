// doctest provides its own main(). Put the implementation macro exactly once,
// in the translation unit that we want to host main()
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "app/cli.h"

using gargoyle::app::parse_cli;

TEST_CASE("defaults: XR mode, no forced quit, h264 codec") {
    char const* argv[] = {"gargoyle"};
    auto r = parse_cli(1, const_cast<char**>(argv));
    REQUIRE(r.has_value());
    CHECK(r->flatmode == false);
    CHECK(r->quit_after_sec == 0);
    CHECK(r->video_codec == gargoyle::video::Codec::H264);
    CHECK_FALSE(r->video_codec_set);
}

TEST_CASE("--flatmode flips renderer") {
    char const* argv[] = {"gargoyle", "--flatmode"};
    auto r = parse_cli(2, const_cast<char**>(argv));
    REQUIRE(r.has_value());
    CHECK(r->flatmode == true);
}

TEST_CASE("--quit-after N") {
    char const* argv[] = {"gargoyle", "--quit-after", "60"};
    auto r = parse_cli(3, const_cast<char**>(argv));
    REQUIRE(r.has_value());
    CHECK(r->quit_after_sec == 60);
}

TEST_CASE("--quit-after without argument errors") {
    char const* argv[] = {"gargoyle", "--quit-after"};
    auto r = parse_cli(2, const_cast<char**>(argv));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error() == 2);
}

TEST_CASE("--quit-after rejects non-integer values") {
    char const* argv[] = {"gargoyle", "--quit-after", "abc"};
    auto r = parse_cli(3, const_cast<char**>(argv));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error() == 2);
}

TEST_CASE("--video-codec accepts h264") {
    char const* argv[] = {"gargoyle", "--video-codec", "h264"};
    auto r = parse_cli(3, const_cast<char**>(argv));
    REQUIRE(r.has_value());
    CHECK(r->video_codec == gargoyle::video::Codec::H264);
    CHECK(r->video_codec_set);
}

TEST_CASE("--video-codec accepts h265") {
    char const* argv[] = {"gargoyle", "--video-codec", "h265"};
    auto r = parse_cli(3, const_cast<char**>(argv));
    REQUIRE(r.has_value());
    CHECK(r->video_codec == gargoyle::video::Codec::H265);
    CHECK(r->video_codec_set);
}

TEST_CASE("--video-codec without argument errors") {
    char const* argv[] = {"gargoyle", "--video-codec"};
    auto r = parse_cli(2, const_cast<char**>(argv));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error() == 2);
}

TEST_CASE("--video-codec rejects unknown codecs") {
    char const* argv[] = {"gargoyle", "--video-codec", "vp9"};
    auto r = parse_cli(3, const_cast<char**>(argv));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error() == 2);
}

TEST_CASE("unknown flag errors") {
    char const* argv[] = {"gargoyle", "--nope"};
    auto r = parse_cli(2, const_cast<char**>(argv));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error() == 2);
}

TEST_CASE("--help") {
    char const* argv[] = {"gargoyle", "--help"};
    auto r = parse_cli(2, const_cast<char**>(argv));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error() == 0);
}
