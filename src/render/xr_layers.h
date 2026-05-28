#pragma once

#include "render/ga_geometry.h"
#include "render/xr_context.h"

namespace gargoyle::render {

// Constructs a standard flat quad layer at the given position and size.
XrCompositionLayerQuad build_quad_layer(
    XrSpace space, XrSwapchain swapchain, int width, int height, XrVector3f position, float meters_w, float meters_h);

// Constructs a curved cylinder composition layer (XrCompositionLayerCylinderKHR).
XrCompositionLayerCylinderKHR build_cylinder_layer(
    XrSpace space, XrSwapchain swapchain, int width, int height, XrVector3f position,
    XrQuaternionf orientation, AngularExtent extent, float radius, XrCompositionLayerFlags flags) noexcept;

// Constructs an equirectangular sphere segment around sphere_center.
// In CGA terms, the layer is the sphere S = C - 1/2 r^2 e_inf; OpenXR's pose
// is C, the center of the sphere, not a tangent point on the surface.
XrCompositionLayerEquirect2KHR build_equirect2_layer(
    XrSpace space, XrSwapchain swapchain, int width, int height, XrVector3f sphere_center,
    XrQuaternionf orientation, AngularExtent extent, float radius, XrCompositionLayerFlags flags) noexcept;

// Constructs the v1 equirectangular layer equivalent of build_equirect2_layer.
XrCompositionLayerEquirectKHR build_equirect_v1_layer(
    XrSpace space, XrSwapchain swapchain, int width, int height, XrVector3f sphere_center,
    XrQuaternionf orientation, float radius, XrCompositionLayerFlags flags) noexcept;

}  // namespace gargoyle::render
