#include "render/ga_geometry.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gargoyle::render {

namespace {
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kMaxCentralAngle = 2.0f * kPi - 0.01f;
constexpr float kMaxVerticalAngle = kPi - 0.002f;

float clamp_horizontal(float radians) noexcept {
  return std::clamp(radians, 0.001f, kMaxCentralAngle);
}

float clamp_vertical(float radians) noexcept {
  return std::clamp(radians, 0.001f, kMaxVerticalAngle);
}

int round_up_even(float value) noexcept {
  int const rounded = static_cast<int>(std::ceil(value));
  return rounded + (rounded % 2);
}

int scaled_dimension(float value, std::uint32_t runtime_limit) noexcept {
  int rounded = std::max(2, round_up_even(value));
  if (runtime_limit > 0 && rounded > static_cast<int>(runtime_limit)) {
    rounded = static_cast<int>(runtime_limit);
  }
  return rounded;
}

float dot(Vec3 const& a, Vec3 const& b) noexcept {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 scale(Vec3 const& v, float s) noexcept {
  return Vec3{.x = v.x * s, .y = v.y * s, .z = v.z * s};
}

Vec3 add(Vec3 const& a, Vec3 const& b) noexcept {
  return Vec3{.x = a.x + b.x, .y = a.y + b.y, .z = a.z + b.z};
}

Vec3 normalize(Vec3 const& v) noexcept {
  float const len2 = dot(v, v);
  if (len2 <= 0.0f) {
    return Vec3{};
  }
  return scale(v, 1.0f / std::sqrt(len2));
}

}  // namespace

Bivector3 wedge(Vec3 const& a, Vec3 const& b) noexcept {
  return Bivector3{
      .b23 = a.y * b.z - a.z * b.y,
      .b31 = a.z * b.x - a.x * b.z,
      .b12 = a.x * b.y - a.y * b.x,
  };
}

Vec3 wedge_dual(Bivector3 const& b) noexcept {
  return Vec3{.x = b.b23, .y = b.b31, .z = b.b12};
}

Rotor3 rotor_angle_plane(float angle_rad, float b23_coeff, float b31_coeff, float b12_coeff) noexcept {
  float const half = angle_rad * 0.5f;
  float const s = std::sin(half);
  return Rotor3{
      .s = std::cos(half),
      .b23 = -b23_coeff * s,
      .b31 = -b31_coeff * s,
      .b12 = -b12_coeff * s,
  };
}

Rotor3 multiply_rotors(Rotor3 const& R, Rotor3 const& S) noexcept {
  return Rotor3{
      .s = R.s * S.s - R.b23 * S.b23 - R.b31 * S.b31 - R.b12 * S.b12,
      .b23 = R.s * S.b23 + R.b23 * S.s - R.b31 * S.b12 + R.b12 * S.b31,
      .b31 = R.s * S.b31 + R.b31 * S.s - R.b12 * S.b23 + R.b23 * S.b12,
      .b12 = R.s * S.b12 + R.b12 * S.s - R.b23 * S.b31 + R.b31 * S.b23,
  };
}

Rotor3 reverse(Rotor3 const& R) noexcept {
  return Rotor3{.s = R.s, .b23 = -R.b23, .b31 = -R.b31, .b12 = -R.b12};
}

Vec3 rotate(Rotor3 const& R, Vec3 const& v) noexcept {
  XrQuaternionf const q = R.to_quaternion();
  Vec3 const u{.x = q.x, .y = q.y, .z = q.z};
  return add(add(scale(u, 2.0f * dot(u, v)),
                 scale(v, q.w * q.w - dot(u, u))),
             scale(wedge_dual(wedge(u, v)), 2.0f * q.w));
}

Rotor3 rotor_from_euler(float pitch_deg, float yaw_deg, float roll_deg) noexcept {
  auto const R_pitch = rotor_angle_plane(pitch_deg * kDegToRad, 1.0f, 0.0f, 0.0f);
  auto const R_yaw = rotor_angle_plane(yaw_deg * kDegToRad, 0.0f, 1.0f, 0.0f);
  auto const R_roll = rotor_angle_plane(roll_deg * kDegToRad, 0.0f, 0.0f, 1.0f);
  return multiply_rotors(R_yaw, multiply_rotors(R_pitch, R_roll));
}

CgaDualSphere cga_dual_sphere(Vec3 center, float radius) noexcept {
  return CgaDualSphere{
      .center = center,
      .radius = radius,
      .einf_weight = -0.5f * radius * radius,
  };
}

AngularExtent angular_extent_from_source_fov(
    float horizontal_fov_deg, float vertical_fov_deg, float source_aspect) noexcept {
  float const horizontal = clamp_horizontal(horizontal_fov_deg * kDegToRad);
  float const vertical = vertical_fov_deg > 0.0f
                             ? vertical_fov_deg * kDegToRad
                             : 2.0f * std::atan(std::tan(horizontal * 0.5f) / source_aspect);
  return AngularExtent{.horizontal = horizontal, .vertical = clamp_vertical(vertical)};
}

AngularExtent angular_extent_from_surface_size(float meters_w, float aspect, float radius) noexcept {
  return AngularExtent{
      .horizontal = clamp_horizontal(meters_w / radius),
      .vertical = clamp_vertical((meters_w / aspect) / radius),
  };
}

RectilinearFrustum rectilinear_frustum(AngularExtent extent) noexcept {
  float const half_h_tan = std::tan(extent.horizontal * 0.5f);
  float const half_v_tan = std::tan(extent.vertical * 0.5f);
  Vec3 const up{.x = 0.0f, .y = 1.0f, .z = 0.0f};
  Vec3 const right{.x = 1.0f, .y = 0.0f, .z = 0.0f};
  Vec3 const left_ray = normalize(Vec3{.x = -half_h_tan, .y = 0.0f, .z = -1.0f});
  Vec3 const right_ray = normalize(Vec3{.x = half_h_tan, .y = 0.0f, .z = -1.0f});
  Vec3 const top_ray = normalize(Vec3{.x = 0.0f, .y = half_v_tan, .z = -1.0f});
  Vec3 const bottom_ray = normalize(Vec3{.x = 0.0f, .y = -half_v_tan, .z = -1.0f});
  return RectilinearFrustum{
      .extent = extent,
      .left_plane = wedge(left_ray, up),
      .right_plane = wedge(up, right_ray),
      .top_plane = wedge(right, top_ray),
      .bottom_plane = wedge(bottom_ray, right),
  };
}

SphericalPanelGeometry spherical_panel_geometry(Vec3 sphere_center,
                                                float radius,
                                                float pitch_deg,
                                                float yaw_deg,
                                                float roll_deg,
                                                float meters_w,
                                                float aspect,
                                                float source_horizontal_fov_deg,
                                                float source_vertical_fov_deg) noexcept {
  AngularExtent const extent = source_horizontal_fov_deg > 0.0f
                                   ? angular_extent_from_source_fov(
                                         source_horizontal_fov_deg, source_vertical_fov_deg, aspect)
                                   : angular_extent_from_surface_size(meters_w, aspect, radius);
  return SphericalPanelGeometry{
      .sphere = cga_dual_sphere(sphere_center, radius),
      .orientation = rotor_from_euler(pitch_deg, yaw_deg, roll_deg),
      .source_frustum = rectilinear_frustum(extent),
      .visible_extent = extent,
  };
}

Vec3 sphere_direction_from_equirect(float longitude, float latitude) noexcept {
  float const cos_lat = std::cos(latitude);
  return normalize(Vec3{
      .x = std::sin(longitude) * cos_lat,
      .y = std::sin(latitude),
      .z = -std::cos(longitude) * cos_lat,
  });
}

RectilinearUv rectilinear_uv_from_sphere_direction(Vec3 const& direction, AngularExtent extent) noexcept {
  if (direction.z >= -0.001f) {
    return RectilinearUv{};
  }
  float const plane_x = -direction.x / direction.z;
  float const plane_y = -direction.y / direction.z;
  float const u = 0.5f + plane_x / (2.0f * std::tan(extent.horizontal * 0.5f));
  float const v = 0.5f + plane_y / (2.0f * std::tan(extent.vertical * 0.5f));
  return RectilinearUv{
      .u = u,
      .v = v,
      .inside = u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f,
  };
}

EquirectBackingLayout equirect_backing_for_patch(int source_width,
                                                 int source_height,
                                                 AngularExtent extent,
                                                 std::uint32_t max_width,
                                                 std::uint32_t max_height) noexcept {
  if (source_width <= 0 || source_height <= 0 || extent.horizontal <= 0.0f || extent.vertical <= 0.0f) {
    return EquirectBackingLayout{};
  }

  int const ideal_width =
      std::max(source_width, round_up_even(static_cast<float>(source_width) * (2.0f * kPi) / extent.horizontal));
  int const ideal_height =
      std::max(source_height, round_up_even(static_cast<float>(source_height) * kPi / extent.vertical));
  float const width_scale =
      max_width > 0 ? static_cast<float>(max_width) / static_cast<float>(ideal_width) : 1.0f;
  float const height_scale =
      max_height > 0 ? static_cast<float>(max_height) / static_cast<float>(ideal_height) : 1.0f;
  float const runtime_scale = std::min({1.0f, width_scale, height_scale});

  EquirectBackingLayout layout{
      .width = scaled_dimension(static_cast<float>(ideal_width) * runtime_scale, max_width),
      .height = scaled_dimension(static_cast<float>(ideal_height) * runtime_scale, max_height),
      .source_rect =
          PixelRect{
              .x = 0,
              .y = 0,
              .width = scaled_dimension(static_cast<float>(source_width) * runtime_scale, max_width),
              .height = scaled_dimension(static_cast<float>(source_height) * runtime_scale, max_height),
          },
  };
  layout.source_rect.width = std::min(layout.source_rect.width, layout.width);
  layout.source_rect.height = std::min(layout.source_rect.height, layout.height);
  layout.source_rect.x = (layout.width - layout.source_rect.width) / 2;
  layout.source_rect.y = (layout.height - layout.source_rect.height) / 2;
  return layout;
}

XrVector3f to_xr(Vec3 const& v) noexcept {
  return XrVector3f{.x = v.x, .y = v.y, .z = v.z};
}

}  // namespace gargoyle::render
