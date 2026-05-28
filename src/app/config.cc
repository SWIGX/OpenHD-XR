#include "app/config.h"

#include <toml++/toml.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <ostream>
#include <string_view>

#include "base/log.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace gargoyle::app {

namespace {

[[nodiscard]] std::optional<std::uint16_t> parse_port(toml::node_view<toml::node> value) {
  auto const parsed = value.value<int>();
  if (!parsed.has_value() || *parsed <= 0 || *parsed > 65535) {
    return std::nullopt;
  }
  return static_cast<std::uint16_t>(*parsed);
}

[[nodiscard]] std::optional<std::chrono::milliseconds> parse_positive_ms(toml::node_view<toml::node> value) {
  auto const parsed = value.value<int>();
  if (!parsed.has_value() || *parsed <= 0) {
    return std::nullopt;
  }
  return std::chrono::milliseconds{*parsed};
}

[[nodiscard]] std::filesystem::path get_executable_directory() {
#ifdef _WIN32
  wchar_t buffer[MAX_PATH];
  GetModuleFileNameW(nullptr, buffer, MAX_PATH);
  return std::filesystem::path(buffer).parent_path();
#else
  char buffer[1024];
  ssize_t len = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
  if (len != -1) {
    buffer[len] = '\0';
    return std::filesystem::path(buffer).parent_path();
  }
  return std::filesystem::current_path();
#endif
}

// Adapter that streams a float in a form TOML always parses back as a float.
// std::ostream emits integer-valued floats without a decimal point (e.g. 3.0f -> "3"),
// which TOML would then read as an integer and reject when value<double>() is requested.
struct TomlFloat {
  float v;
};

std::ostream& operator<<(std::ostream& os, TomlFloat f) {
  os << f.v;
  if (std::isfinite(f.v) && f.v == std::floor(f.v) && std::abs(f.v) < 1e15f) {
    os << ".0";
  }
  return os;
}

[[nodiscard]] constexpr std::string_view placement_to_string(hud::HudPlacement p) noexcept {
  switch (p) {
    case hud::HudPlacement::WorldLocked: return "worldlocked";
    case hud::HudPlacement::HeadLocked: break;
  }
  return "headlocked";
}

[[nodiscard]] constexpr std::string_view layer_type_to_string(hud::PanelLayerType t) noexcept {
  switch (t) {
    case hud::PanelLayerType::Auto: return "auto";
    case hud::PanelLayerType::Flat: return "flat";
    case hud::PanelLayerType::Cylinder: return "cylinder";
    case hud::PanelLayerType::Equirect: return "equirect";
    case hud::PanelLayerType::Equirect2: return "equirect2";
  }
  return "auto";
}

[[nodiscard]] std::optional<hud::PanelLayerType> layer_type_from_string(std::string_view s) noexcept {
  if (s == "auto")
    return hud::PanelLayerType::Auto;
  if (s == "flat")
    return hud::PanelLayerType::Flat;
  if (s == "cylinder")
    return hud::PanelLayerType::Cylinder;
  if (s == "equirect")
    return hud::PanelLayerType::Equirect;
  if (s == "equirect2")
    return hud::PanelLayerType::Equirect2;
  return std::nullopt;
}

[[nodiscard]] std::optional<hud::HudPlacement> placement_from_string(std::string_view s) noexcept {
  if (s == "headlocked")
    return hud::HudPlacement::HeadLocked;
  if (s == "worldlocked")
    return hud::HudPlacement::WorldLocked;
  return std::nullopt;
}

void read_bool(toml::node_view<toml::node> v, bool& out) {
  if (auto const p = v.value<bool>(); p.has_value()) {
    out = *p;
  }
}

void read_float(toml::node_view<toml::node> v, float& out) {
  if (auto const p = v.value<double>(); p.has_value()) {
    out = static_cast<float>(*p);
  }
}

void read_placement(toml::node_view<toml::node> v, hud::HudPlacement& out) {
  if (auto const s = v.value<std::string_view>(); s.has_value()) {
    if (auto const parsed = placement_from_string(*s); parsed.has_value()) {
      out = *parsed;
    }
  }
}

void read_layer_type(toml::node_view<toml::node> v, hud::PanelLayerType& out) {
  if (auto const s = v.value<std::string_view>(); s.has_value()) {
    if (auto const parsed = layer_type_from_string(*s); parsed.has_value()) {
      out = *parsed;
    }
  }
}

void read_color(toml::node_view<toml::node> v, std::array<float, 4>& out) {
  if (auto const* arr = v.as_array()) {
    if (arr->size() == 4) {
      for (size_t i = 0; i < 4; ++i) {
        if (auto val = arr->get(i)->value<double>()) {
          out[i] = static_cast<float>(*val);
        }
      }
    }
  }
}

void parse_panel(toml::node_view<toml::node> section, hud::PanelConfig& panel, bool is_metrics) {
  read_bool(section["visible"], panel.visible);
  read_placement(section["placement"], panel.placement);
  read_float(section["scale"], panel.scale);
  read_float(section["depth"], panel.depth);
  read_float(section["x_offset"], panel.x_offset);
  read_float(section["y_offset"], panel.y_offset);
  read_float(section["pitch"], panel.pitch);
  read_float(section["yaw"], panel.yaw);
  read_float(section["roll"], panel.roll);
  read_float(section["radius"], panel.radius);
  read_layer_type(section["layer_type"], panel.layer_type);

  if (is_metrics) {
    if (panel.layer_type == hud::PanelLayerType::Equirect || panel.layer_type == hud::PanelLayerType::Equirect2) {
      panel.layer_type = hud::PanelLayerType::Auto;
    }
  } else {
    read_float(section["source_horizontal_fov_deg"], panel.source_horizontal_fov_deg);
    read_float(section["source_vertical_fov_deg"], panel.source_vertical_fov_deg);
    read_color(section["padded_sphere_color"], panel.padded_sphere_color);
  }
}

void write_panel(std::ostream& out, std::string_view section_name, hud::PanelConfig const& panel, bool is_metrics) {
  out << "[" << section_name << "]\n"
      << "visible = " << (panel.visible ? "true" : "false") << "\n"
      << "placement = \"" << placement_to_string(panel.placement) << "\"\n"
      << "layer_type = \"" << layer_type_to_string(panel.layer_type) << "\"\n"
      << "scale = " << TomlFloat{panel.scale} << "\n"
      << "depth = " << TomlFloat{panel.depth} << "\n"
      << "x_offset = " << TomlFloat{panel.x_offset} << "\n"
      << "y_offset = " << TomlFloat{panel.y_offset} << "\n"
      << "pitch = " << TomlFloat{panel.pitch} << "\n"
      << "yaw = " << TomlFloat{panel.yaw} << "\n"
      << "roll = " << TomlFloat{panel.roll} << "\n"
      << "radius = " << TomlFloat{panel.radius} << "\n";
  if (!is_metrics) {
    out << "source_horizontal_fov_deg = " << TomlFloat{panel.source_horizontal_fov_deg} << "\n"
        << "source_vertical_fov_deg = " << TomlFloat{panel.source_vertical_fov_deg} << "\n"
        << "padded_sphere_color = [" << TomlFloat{panel.padded_sphere_color[0]} << ", "
                                    << TomlFloat{panel.padded_sphere_color[1]} << ", "
                                    << TomlFloat{panel.padded_sphere_color[2]} << ", "
                                    << TomlFloat{panel.padded_sphere_color[3]} << "]\n";
  }
}

void write_default_config(std::filesystem::path const& path) {
  std::ofstream out{path};
  if (!out) {
    return;
  }
  out << "# Default configuration for gargoyle\n\n"
      << "[app]\n"
      << "flatmode = false\n\n"
      << "[video]\n"
      << "port = 5600\n"
      << "codec = \"h264\"\n\n"
      << "[mavlink]\n"
      << "port = 14550\n\n"
      << "[metrics]\n"
      << "log_enabled = true\n"
      << "panel_enabled = true\n"
      << "panel_latency_window_ms = 250\n"
      << "log_latency_window_ms = 5000\n\n";
  write_panel(out, "video.xr", defaults::kVideoLayout, false);
  out << "\n"
      << "[hud]\n"
      << "mavlink_visible = false\n\n";
  write_panel(out, "hud.metrics", defaults::kMetricsLayout, true);
  GG_INFO("Created default configuration file at {}", path.string());
}

}  // namespace

std::expected<AppConfig, std::string> load_config(ParsedCli const& cli, std::string_view fallback_path) {
  AppConfig settings;
  std::filesystem::path config_path{fallback_path};
  if (config_path.is_relative()) {
    config_path = get_executable_directory() / config_path;
  }

  if (cli.force_config_creation || !std::filesystem::exists(config_path)) {
    write_default_config(config_path);
  }

  if (std::filesystem::exists(config_path)) {
    try {
      auto tbl = toml::parse_file(config_path.string());

      if (auto const v = parse_port(tbl["video"]["port"]); v.has_value()) {
        settings.video_port = *v;
      }
      if (auto const v = tbl["video"]["codec"].value<std::string_view>(); v.has_value()) {
        if (*v == "h265")
          settings.video_codec = video::Codec::H265;
        else if (*v == "h264")
          settings.video_codec = video::Codec::H264;
      }

      if (auto const v = parse_port(tbl["mavlink"]["port"]); v.has_value()) {
        settings.mavlink_port = *v;
      }

      if (auto const v = tbl["metrics"]["log_enabled"].value<bool>(); v.has_value()) {
        settings.metrics_log_enabled = *v;
      }
      if (auto const v = tbl["metrics"]["panel_enabled"].value<bool>(); v.has_value()) {
        settings.metrics_panel_enabled = *v;
      }
      if (auto const v = parse_positive_ms(tbl["metrics"]["panel_latency_window_ms"]); v.has_value()) {
        settings.metrics_panel_latency_window = *v;
      }
      if (auto const v = parse_positive_ms(tbl["metrics"]["log_latency_window_ms"]); v.has_value()) {
        settings.metrics_log_latency_window = *v;
      }
      if (auto const v = parse_positive_ms(tbl["metrics"]["drain_interval_ms"]); v.has_value()) {
        settings.metrics_drain_interval = *v;
      }
      if (auto const v = parse_positive_ms(tbl["metrics"]["log_interval_ms"]); v.has_value()) {
        settings.metrics_log_interval = *v;
      }
      if (auto const v = parse_positive_ms(tbl["metrics"]["panel_interval_ms"]); v.has_value()) {
        settings.metrics_panel_interval = *v;
      }
      if (auto const v = parse_positive_ms(tbl["metrics"]["panel_rate_interval_ms"]); v.has_value()) {
        settings.metrics_panel_rate_interval = *v;
      }

      if (auto const v = tbl["app"]["flatmode"].value<bool>(); v.has_value()) {
        settings.flatmode = *v;
      }

      if (auto const v = tbl["hud"]["mavlink_visible"].value<bool>(); v.has_value()) {
        settings.mavlink_visible = *v;
      }

      parse_panel(tbl["hud"]["metrics"], settings.metrics_layout, true);
      parse_panel(tbl["video"]["xr"], settings.video_layout, false);

    } catch (toml::parse_error const& err) {
      return std::unexpected(std::string(err.description()));
    }
  } else {
    GG_INFO("Config file {} not found. Using defaults.", config_path.string());
  }

  // CLI overrides
  if (cli.flatmode) {
    settings.flatmode = true;
  }
  if (cli.quit_after_sec != 0) {
    settings.quit_after_sec = cli.quit_after_sec;
  }

  if (cli.video_codec_set) {
    settings.video_codec = cli.video_codec;
  }

  return settings;
}

}  // namespace gargoyle::app
