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
    std::array<glm::mat4, 6> shadowVp{};
  };
  std::array<Light, maxLights> lights{};
};
static_assert(sizeof(FrameData::Light) == 448);
static_assert(offsetof(FrameData, lights) == 112);
static_assert(sizeof(FrameData) == 112 + maxLights * 448);
}  // namespace whzengine::detail
