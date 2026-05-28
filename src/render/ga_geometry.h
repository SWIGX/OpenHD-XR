#pragma once

#include <cstdint>

#include "render/xr_context.h"

namespace gargoyle::render {

// Euclidean vector in the e1/e2/e3 basis used by the 3D geometric algebra G_3.
struct Vec3 {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;
};

// Bivector in G_3. The coefficients correspond to the oriented coordinate
// planes e23, e31, and e12.
struct Bivector3 {
  float b23 = 0.0f;
  float b31 = 0.0f;
  float b12 = 0.0f;
};

// Rotor in the even subalgebra G_3^+.
// R = s + b23*e23 + b31*e31 + b12*e12.
struct Rotor3 {
  float s = 1.0f;
  float b23 = 0.0f;
  float b31 = 0.0f;
  float b12 = 0.0f;

  [[nodiscard]] XrQuaternionf to_quaternion() const noexcept {
    return XrQuaternionf{-b23, -b31, -b12, s};
  }

  [[nodiscard]] static Rotor3 from_quaternion(XrQuaternionf const& q) noexcept {
    return Rotor3{q.w, -q.x, -q.y, -q.z};
  }
};

// Unit-weight dual sphere in the conformal model:
//   sigma = c - 1/2*r^2*e_inf
// Only the Euclidean parameters are needed by OpenXR, but this keeps the
// sphere-center/radius construction explicit at the geometry boundary.
struct CgaDualSphere {
  Vec3 center{};
  float radius = 0.0f;
  float einf_weight = 0.0f;
};

struct AngularExtent {
  float horizontal = 0.0f;
  float vertical = 0.0f;
};

struct RectilinearFrustum {
  AngularExtent extent{};
  Bivector3 left_plane{};
  Bivector3 right_plane{};
  Bivector3 top_plane{};
  Bivector3 bottom_plane{};
};

struct SphericalPanelGeometry {
  CgaDualSphere sphere{};
  Rotor3 orientation{};
  RectilinearFrustum source_frustum{};
  AngularExtent visible_extent{};
};

struct RectilinearUv {
  float u = 0.0f;
  float v = 0.0f;
  bool inside = false;
};

struct PixelRect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

struct EquirectBackingLayout {
  int width = 0;
  int height = 0;
  PixelRect source_rect{};
};

[[nodiscard]] Vec3 wedge_dual(Bivector3 const& b) noexcept;
[[nodiscard]] Bivector3 wedge(Vec3 const& a, Vec3 const& b) noexcept;

// Generates a rotor for a rotation angle in a specific bivector plane.
// Ref: "Geometric Algebra for Computer Science", Eq. 7.5.
[[nodiscard]] Rotor3 rotor_angle_plane(float angle_rad, float b23_coeff, float b31_coeff, float b12_coeff) noexcept;

// Computes the geometric product R*S in G_3^+.
// Ref: "Geometric Algebra for Computer Science", Section 7.4.
[[nodiscard]] Rotor3 multiply_rotors(Rotor3 const& R, Rotor3 const& S) noexcept;

[[nodiscard]] Rotor3 reverse(Rotor3 const& R) noexcept;
[[nodiscard]] Vec3 rotate(Rotor3 const& R, Vec3 const& v) noexcept;
[[nodiscard]] Rotor3 rotor_from_euler(float pitch_deg, float yaw_deg, float roll_deg) noexcept;

[[nodiscard]] CgaDualSphere cga_dual_sphere(Vec3 center, float radius) noexcept;
[[nodiscard]] AngularExtent angular_extent_from_source_fov(
    float horizontal_fov_deg, float vertical_fov_deg, float source_aspect) noexcept;
[[nodiscard]] AngularExtent angular_extent_from_surface_size(float meters_w, float aspect, float radius) noexcept;
[[nodiscard]] RectilinearFrustum rectilinear_frustum(AngularExtent extent) noexcept;
[[nodiscard]] SphericalPanelGeometry spherical_panel_geometry(Vec3 sphere_center,
                                                              float radius,
                                                              float pitch_deg,
                                                              float yaw_deg,
                                                              float roll_deg,
                                                              float meters_w,
                                                              float aspect,
                                                              float source_horizontal_fov_deg,
                                                              float source_vertical_fov_deg) noexcept;

[[nodiscard]] Vec3 sphere_direction_from_equirect(float longitude, float latitude) noexcept;
[[nodiscard]] RectilinearUv rectilinear_uv_from_sphere_direction(Vec3 const& direction,
                                                                 AngularExtent extent) noexcept;
[[nodiscard]] EquirectBackingLayout equirect_backing_for_patch(int source_width,
                                                               int source_height,
                                                               AngularExtent extent,
                                                               std::uint32_t max_width = 0,
                                                               std::uint32_t max_height = 0) noexcept;
[[nodiscard]] XrVector3f to_xr(Vec3 const& v) noexcept;

}  // namespace gargoyle::render
