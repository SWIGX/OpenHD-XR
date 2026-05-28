#include <doctest.h>

#include <cmath>
#include <numbers>

#include "render/xr_layers.h"

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

void check_quaternion_near(XrQuaternionf const& actual, XrQuaternionf const& expected) {
  CHECK(actual.x == doctest::Approx(expected.x));
  CHECK(actual.y == doctest::Approx(expected.y));
  CHECK(actual.z == doctest::Approx(expected.z));
  CHECK(actual.w == doctest::Approx(expected.w));
}

struct ScreenPoint {
  float x = 0.0f;
  float y = 0.0f;
};

ScreenPoint project_from_sphere_center(gargoyle::render::Vec3 const& direction) {
  return ScreenPoint{
      .x = -direction.x / direction.z,
      .y = -direction.y / direction.z,
  };
}

}  // namespace

TEST_CASE("rotor_from_euler builds OpenXR orientation through GA bivector planes") {
  XrQuaternionf const q = gargoyle::render::rotor_from_euler(0.0f, 90.0f, 0.0f).to_quaternion();

  check_quaternion_near(q,
                        XrQuaternionf{
                            .x = 0.0f,
                            .y = std::sin(kPi * 0.25f),
                            .z = 0.0f,
                            .w = std::cos(kPi * 0.25f),
                        });
}

TEST_CASE("equirect2 layer uses the configured position as the sphere center") {
  XrVector3f const sphere_center{.x = 0.25f, .y = -0.5f, .z = 0.0f};
  XrQuaternionf const orientation{.x = 0.0f, .y = 0.0f, .z = 0.0f, .w = 1.0f};
  gargoyle::render::AngularExtent const extent{.horizontal = 2.0f, .vertical = 1.0f};

  XrCompositionLayerEquirect2KHR const layer = gargoyle::render::build_equirect2_layer(
      XR_NULL_HANDLE, XR_NULL_HANDLE, 640, 360, sphere_center, orientation, extent, 2.0f, 0);

  CHECK(layer.pose.position.x == doctest::Approx(sphere_center.x));
  CHECK(layer.pose.position.y == doctest::Approx(sphere_center.y));
  CHECK(layer.pose.position.z == doctest::Approx(sphere_center.z));
  check_quaternion_near(layer.pose.orientation, orientation);
  CHECK(layer.radius == doctest::Approx(2.0f));
  CHECK(layer.centralHorizontalAngle == doctest::Approx(2.0f));
  CHECK(layer.upperVerticalAngle == doctest::Approx(0.5f));
  CHECK(layer.lowerVerticalAngle == doctest::Approx(-0.5f));
}

TEST_CASE("equirect v1 uses a full equirectangular backing texture") {
  XrVector3f const sphere_center{.x = 0.0f, .y = 0.0f, .z = 0.0f};
  XrQuaternionf const orientation{.x = 0.0f, .y = 0.0f, .z = 0.0f, .w = 1.0f};

  XrCompositionLayerEquirectKHR const layer = gargoyle::render::build_equirect_v1_layer(
      XR_NULL_HANDLE, XR_NULL_HANDLE, 640, 360, sphere_center, orientation, 2.0f, 0);

  CHECK(layer.pose.position.z == doctest::Approx(0.0f));
  CHECK(layer.scale.x == doctest::Approx(1.0f));
  CHECK(layer.bias.x == doctest::Approx(0.0f));
  CHECK(layer.scale.y == doctest::Approx(1.0f));
  CHECK(layer.bias.y == doctest::Approx(0.0f));
}

TEST_CASE("source horizontal FOV derives vertical FOV from source aspect") {
  gargoyle::render::AngularExtent const extent =
      gargoyle::render::angular_extent_from_source_fov(90.0f, 0.0f, 16.0f / 9.0f);

  CHECK(extent.horizontal == doctest::Approx(kPi * 0.5f));
  CHECK(extent.vertical == doctest::Approx(2.0f * std::atan(9.0f / 16.0f)));
}

TEST_CASE("spherical panel geometry uses a CGA dual sphere and source frustum") {
  gargoyle::render::SphericalPanelGeometry const geometry = gargoyle::render::spherical_panel_geometry(
      gargoyle::render::Vec3{.x = 0.25f, .y = -0.25f, .z = 0.0f},
      2.0f,
      0.0f,
      90.0f,
      0.0f,
      3.2f,
      16.0f / 9.0f,
      90.0f,
      0.0f);

  CHECK(geometry.sphere.center.x == doctest::Approx(0.25f));
  CHECK(geometry.sphere.radius == doctest::Approx(2.0f));
  CHECK(geometry.sphere.einf_weight == doctest::Approx(-2.0f));
  CHECK(geometry.visible_extent.horizontal == doctest::Approx(kPi * 0.5f));
  CHECK(std::abs(geometry.source_frustum.right_plane.b23) > 0.0f);
  check_quaternion_near(geometry.orientation.to_quaternion(),
                        XrQuaternionf{
                            .x = 0.0f,
                            .y = std::sin(kPi * 0.25f),
                            .z = 0.0f,
                            .w = std::cos(kPi * 0.25f),
                        });
}

TEST_CASE("equirect v1 backing keeps a finite source FOV instead of wrapping it around the head") {
  gargoyle::render::AngularExtent const extent =
      gargoyle::render::angular_extent_from_source_fov(90.0f, 60.0f, 16.0f / 9.0f);

  gargoyle::render::EquirectBackingLayout const layout =
      gargoyle::render::equirect_backing_for_patch(1280, 720, extent);

  CHECK(layout.width == 5120);
  CHECK(layout.height == 2160);
  CHECK(layout.source_rect.width == 1280);
  CHECK(layout.source_rect.height == 720);
  CHECK(layout.source_rect.x == 1920);
  CHECK(layout.source_rect.y == 720);
  CHECK(static_cast<float>(layout.source_rect.width) / static_cast<float>(layout.width) ==
        doctest::Approx(extent.horizontal / (2.0f * kPi)).epsilon(0.001f));
  CHECK(static_cast<float>(layout.source_rect.height) / static_cast<float>(layout.height) ==
        doctest::Approx(extent.vertical / kPi).epsilon(0.001f));
}

TEST_CASE("equirect v1 backing downscales uniformly when runtime swapchain limits are lower") {
  gargoyle::render::AngularExtent const extent =
      gargoyle::render::angular_extent_from_source_fov(90.0f, 60.0f, 16.0f / 9.0f);

  gargoyle::render::EquirectBackingLayout const layout =
      gargoyle::render::equirect_backing_for_patch(1280, 720, extent, 4096, 4096);

  CHECK(layout.width == 4096);
  CHECK(layout.height == 1728);
  CHECK(layout.source_rect.width == 1024);
  CHECK(layout.source_rect.height == 576);
  CHECK(static_cast<float>(layout.source_rect.width) / static_cast<float>(layout.source_rect.height) ==
        doctest::Approx(16.0f / 9.0f));
  CHECK(static_cast<float>(layout.source_rect.width) / static_cast<float>(layout.width) ==
        doctest::Approx(extent.horizontal / (2.0f * kPi)).epsilon(0.001f));
}

TEST_CASE("finite equirect patch visibly bends horizontal video rows on the sphere") {
  gargoyle::render::AngularExtent const extent =
      gargoyle::render::angular_extent_from_source_fov(90.0f, 60.0f, 16.0f / 9.0f);

  ScreenPoint const top_center = project_from_sphere_center(
      gargoyle::render::sphere_direction_from_equirect(0.0f, extent.vertical * 0.5f));
  ScreenPoint const top_corner = project_from_sphere_center(
      gargoyle::render::sphere_direction_from_equirect(extent.horizontal * 0.5f, extent.vertical * 0.5f));
  ScreenPoint const bottom_center = project_from_sphere_center(
      gargoyle::render::sphere_direction_from_equirect(0.0f, -extent.vertical * 0.5f));
  ScreenPoint const bottom_corner = project_from_sphere_center(
      gargoyle::render::sphere_direction_from_equirect(extent.horizontal * 0.5f, -extent.vertical * 0.5f));

  CHECK(top_corner.y > top_center.y);
  CHECK(bottom_corner.y < bottom_center.y);
  CHECK(top_corner.y - top_center.y == doctest::Approx(0.2391f).epsilon(0.001f));
}
