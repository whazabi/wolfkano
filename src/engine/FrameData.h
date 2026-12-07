#pragma once

#include "Renderer.h"

namespace whzengine::detail {
struct FrameData {
  glm::mat4 view{1};
  glm::vec4 camera{}, settings{};
  glm::vec4 ambientCount{};  // Ambient fill RGB and the number of active lights
  struct Light {
    glm::vec4 position{};   // XYZ position, light type
    glm::vec4 direction{};  // XYZ direction toward the light, first shadow layer
    glm::vec4 color{};
    glm::vec4 cone{};  // Outer and inner cosines, cube projection flag
    // Shadow filter: light size in shadow UV (see PrepareLights), the shadow
    // projection's near and far distances, and the filter (ShadowFilterMode).
    glm::vec4 shadow{};
    std::array<glm::mat4, 6> shadowVp{};
  };
  // Values of Light::shadow.w, shared with lighting.slang.
  enum ShadowFilterMode { ShadowPCF = 0, ShadowPCSSPerspective = 1, ShadowPCSSOrthographic = 2 };
  std::array<Light, maxLights> lights{};
  // NDC to camera-relative world space: the inverse of projection * view without
  // the camera translation, so view rays stay precise far from the origin.
  glm::mat4 inverseViewRotationProjection{1};
  struct Dome {
    glm::mat4 rotation{1};  // World to dome texture space
    glm::vec4 scaleMips{};  // Radiance scale RGB, world probe mip count (0 = no dome)
    glm::vec4 flags{};      // Background enable
    // Residual irradiance spherical harmonics in dome space (EnvironmentPass::Lighting).
    std::array<glm::vec4, 9> irradiance{};
  } dome;
  // X: this frame's index into the temporal noise sequence, which rotates
  // stochastic filter taps from frame to frame so TAA averages them.
  // YZ: the G-buffer's TAA jitter in NDC, which depth reconstruction removes.
  glm::vec4 noise{};
  // Camera-relative world space to clip space (projection * view without
  // translation, unjittered): the inverse of inverseViewRotationProjection.
  glm::mat4 viewRotationProjection{1};
};
static_assert(sizeof(FrameData::Light) == 464);
static_assert(sizeof(FrameData::Dome) == 240);
static_assert(offsetof(FrameData, lights) == 112);
static_assert(offsetof(FrameData, inverseViewRotationProjection) == 112 + maxLights * 464);
static_assert(offsetof(FrameData, dome) == 112 + maxLights * 464 + 64);
static_assert(offsetof(FrameData, noise) == 112 + maxLights * 464 + 64 + 240);
static_assert(offsetof(FrameData, viewRotationProjection) ==
              112 + maxLights * 464 + 64 + 240 + 16);
static_assert(sizeof(FrameData) == 112 + maxLights * 464 + 64 + 240 + 16 + 64);
}  // namespace whzengine::detail
