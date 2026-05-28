#include "render/xr_layers.h"

namespace gargoyle::render {

XrCompositionLayerQuad build_quad_layer(
    XrSpace space, XrSwapchain swapchain, int width, int height, XrVector3f position, float meters_w, float meters_h) {
  XrCompositionLayerQuad layer{XR_TYPE_COMPOSITION_LAYER_QUAD};
  layer.space = space;
  layer.layerFlags = 0;
  layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
  layer.subImage.swapchain = swapchain;
  layer.subImage.imageRect.offset = {0, 0};
  layer.subImage.imageRect.extent = {width, height};
  layer.pose.orientation = {0.0f, 0.0f, 0.0f, 1.0f};
  layer.pose.position = position;
  layer.size = {meters_w, meters_h};
  return layer;
}

XrCompositionLayerCylinderKHR build_cylinder_layer(
    XrSpace space, XrSwapchain swapchain, int width, int height, XrVector3f position,
    XrQuaternionf orientation, AngularExtent extent, float radius, XrCompositionLayerFlags flags) noexcept {
  XrCompositionLayerCylinderKHR layer{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
  layer.space = space;
  layer.layerFlags = flags;
  layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
  layer.subImage.swapchain = swapchain;
  layer.subImage.imageRect.offset = {0, 0};
  layer.subImage.imageRect.extent = {width, height};
  layer.pose = XrPosef{.orientation = orientation, .position = position};
  layer.radius = radius;
  layer.centralAngle = extent.horizontal;
  layer.aspectRatio = extent.horizontal / extent.vertical;
  return layer;
}

XrCompositionLayerEquirect2KHR build_equirect2_layer(
    XrSpace space, XrSwapchain swapchain, int width, int height, XrVector3f sphere_center,
    XrQuaternionf orientation, AngularExtent extent, float radius, XrCompositionLayerFlags flags) noexcept {
  XrCompositionLayerEquirect2KHR layer{XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR};
  layer.layerFlags = flags;
  layer.space = space;
  layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
  layer.subImage.swapchain = swapchain;
  layer.subImage.imageRect.offset = {0, 0};
  layer.subImage.imageRect.extent = {width, height};
  layer.pose = XrPosef{.orientation = orientation, .position = sphere_center};
  layer.radius = radius;
  layer.centralHorizontalAngle = extent.horizontal;
  layer.upperVerticalAngle = extent.vertical * 0.5f;
  layer.lowerVerticalAngle = -extent.vertical * 0.5f;

  return layer;
}

XrCompositionLayerEquirectKHR build_equirect_v1_layer(
    XrSpace space, XrSwapchain swapchain, int width, int height, XrVector3f sphere_center,
    XrQuaternionf orientation, float radius, XrCompositionLayerFlags flags) noexcept {
  XrCompositionLayerEquirectKHR layer{XR_TYPE_COMPOSITION_LAYER_EQUIRECT_KHR};
  layer.layerFlags = flags;
  layer.space = space;
  layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
  layer.subImage.swapchain = swapchain;
  layer.subImage.imageRect.offset = {0, 0};
  layer.subImage.imageRect.extent = {width, height};
  layer.pose = XrPosef{.orientation = orientation, .position = sphere_center};
  layer.radius = radius;
  layer.scale = XrVector2f{1.0f, 1.0f};
  layer.bias = XrVector2f{0.0f, 0.0f};

  return layer;
}

}  // namespace gargoyle::render
