#include <doctest.h>

#include <filesystem>
#include <fstream>

#include "app/config.h"
#include "hud/hud_config.h"
#include "video/codec.h"

namespace {

std::filesystem::path temp_config_path(char const* name) {
  return std::filesystem::temp_directory_path() / name;
}

}  // namespace

TEST_CASE("load_config preserves TOML codec when CLI did not set codec") {
  auto const path = temp_config_path("gargoyle_config_codec_test.toml");
  {
    std::ofstream out{path};
    out << "[video]\ncodec = \"h265\"\n";
  }

  gargoyle::app::ParsedCli cli{};
  auto config = gargoyle::app::load_config(cli, path.string());
  std::filesystem::remove(path);

  REQUIRE(config.has_value());
  CHECK(config->video_codec == gargoyle::video::Codec::H265);
}

TEST_CASE("load_config lets explicit CLI codec override TOML codec") {
  auto const path = temp_config_path("gargoyle_config_codec_override_test.toml");
  {
    std::ofstream out{path};
    out << "[video]\ncodec = \"h265\"\n";
  }

  gargoyle::app::ParsedCli cli{};
  cli.video_codec = gargoyle::video::Codec::H264;
  cli.video_codec_set = true;
  auto config = gargoyle::app::load_config(cli, path.string());
  std::filesystem::remove(path);

  REQUIRE(config.has_value());
  CHECK(config->video_codec == gargoyle::video::Codec::H264);
}

TEST_CASE("load_config reads metrics latency window from TOML") {
  auto const path = temp_config_path("gargoyle_config_metrics_window_test.toml");
  {
    std::ofstream out{path};
    out << "[metrics]\npanel_latency_window_ms = 375\n";
  }

  gargoyle::app::ParsedCli cli{};
  auto config = gargoyle::app::load_config(cli, path.string());
  std::filesystem::remove(path);

  REQUIRE(config.has_value());
  CHECK(config->metrics_panel_latency_window == std::chrono::milliseconds{375});
}

TEST_CASE("load_config parses metrics HUD panel and video properties from TOML") {
  auto const path = temp_config_path("gargoyle_config_hud_metrics_test.toml");
  {
    std::ofstream out{path};
    out << "[hud.metrics]\n"
        << "visible = true\n"
        << "placement = \"worldlocked\"\n"
        << "scale = 1.5\n"
        << "depth = 2.5\n"
        << "x_offset = 0.2\n"
        << "y_offset = -0.8\n"
        << "pitch = 12.0\n"
        << "yaw = -8.0\n"
        << "roll = 2.0\n"
        << "radius = 1.8\n\n"
        << "[video.xr]\n"
        << "visible = true\n"
        << "placement = \"headlocked\"\n"
        << "scale = 0.8\n"
        << "depth = 3.0\n"
        << "x_offset = -0.1\n"
        << "y_offset = 0.1\n"
        << "pitch = 5.0\n"
        << "yaw = 5.0\n"
        << "roll = -1.0\n"
        << "radius = 3.5\n"
        << "source_horizontal_fov_deg = 110.0\n"
        << "source_vertical_fov_deg = 65.0\n";
  }

  gargoyle::app::ParsedCli cli{};
  auto config = gargoyle::app::load_config(cli, path.string());
  std::filesystem::remove(path);

  REQUIRE(config.has_value());

  gargoyle::hud::PanelConfig const expected_metrics{
      .visible = true,
      .placement = gargoyle::hud::HudPlacement::WorldLocked,
      .scale = 1.5f,
      .depth = 2.5f,
      .x_offset = 0.2f,
      .y_offset = -0.8f,
      .pitch = 12.0f,
      .yaw = -8.0f,
      .roll = 2.0f,
      .radius = 1.8f,
  };
  gargoyle::hud::PanelConfig const expected_video{
      .visible = true,
      .placement = gargoyle::hud::HudPlacement::HeadLocked,
      .scale = 0.8f,
      .depth = 3.0f,
      .x_offset = -0.1f,
      .y_offset = 0.1f,
      .pitch = 5.0f,
      .yaw = 5.0f,
      .roll = -1.0f,
      .radius = 3.5f,
      .source_horizontal_fov_deg = 110.0f,
      .source_vertical_fov_deg = 65.0f,
  };
  CHECK(config->metrics_layout == expected_metrics);
  CHECK(config->video_layout == expected_video);
}

TEST_CASE("load_config auto-creates missing TOML config file with defaults") {
  auto const path = temp_config_path("gargoyle_config_missing_test.toml");
  std::filesystem::remove(path);

  gargoyle::app::ParsedCli cli{};
  auto config = gargoyle::app::load_config(cli, path.string());

  REQUIRE(std::filesystem::exists(path));
  std::filesystem::remove(path);

  REQUIRE(config.has_value());
  CHECK(config->video_port == 5600);
  CHECK(config->flatmode == false);
  CHECK(config->metrics_layout == gargoyle::app::defaults::kMetricsLayout);
  CHECK(config->video_layout == gargoyle::app::defaults::kVideoLayout);
}

TEST_CASE("load_config parses flatmode from TOML") {
  auto const path = temp_config_path("gargoyle_config_flatmode_test.toml");
  {
    std::ofstream out{path};
    out << "[app]\nflatmode = true\n";
  }

  gargoyle::app::ParsedCli cli{};
  auto config = gargoyle::app::load_config(cli, path.string());
  std::filesystem::remove(path);

  REQUIRE(config.has_value());
  CHECK(config->flatmode == true);
}

TEST_CASE("load_config parses layer_type and padded_sphere_color from TOML") {
  auto const path = temp_config_path("gargoyle_config_layer_type_and_color_test.toml");
  {
    std::ofstream out{path};
    out << "[hud.metrics]\n"
        << "layer_type = \"cylinder\"\n"
        << "[video.xr]\n"
        << "layer_type = \"flat\"\n"
        << "padded_sphere_color = [0.1, 0.2, 0.3, 0.4]\n";
  }

  gargoyle::app::ParsedCli cli{};
  auto config = gargoyle::app::load_config(cli, path.string());
  std::filesystem::remove(path);

  REQUIRE(config.has_value());
  CHECK(config->metrics_layout.layer_type == gargoyle::hud::PanelLayerType::Cylinder);
  CHECK(config->video_layout.layer_type == gargoyle::hud::PanelLayerType::Flat);
  std::array<float, 4> const expected_color{0.1f, 0.2f, 0.3f, 0.4f};
  CHECK(config->video_layout.padded_sphere_color == expected_color);
}
