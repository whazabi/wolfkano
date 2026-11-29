#pragma once

#include <array>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/matrix.hpp>
#include <volk.h>

namespace whzengine {

inline constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
inline constexpr VkCompareOp kDepthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
inline constexpr float kDepthClear = 0.0f;

// Vulkan [0, 1] clip space with the physical near plane at 1 and far at 0.
// Compute the reversed coefficients directly so a large far/near ratio does
// not lose the small depth coefficient to subtraction from a rounded value.
inline glm::mat4 PerspectiveProjection(double fov, double aspect, double nearPlane,
                                       double farPlane) {
  return glm::mat4(glm::perspectiveRH_ZO(fov, aspect, farPlane, nearPlane));
}

inline glm::mat4 OrthographicProjection(double left, double right, double bottom,
                                        double top, double nearPlane, double farPlane) {
  return glm::mat4(glm::orthoRH_ZO(left, right, bottom, top, farPlane, nearPlane));
}

// Plane order matches the culling shader: left, bottom, right, top, near, far.
inline std::array<glm::vec4, 6> FrustumPlanes(const glm::mat4& viewProjection) {
  const auto rows = glm::transpose(viewProjection);
  return {rows[3] + rows[0], rows[3] + rows[1], rows[3] - rows[0],
          rows[3] - rows[1], rows[3] - rows[2], rows[2]};
}

}  // namespace whzengine
