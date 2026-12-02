#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>

namespace whzengine {

// Batch vertices are stored as two streams in one buffer: float3 object-space
// positions, which shadow passes read alone, followed by these attributes.
// Matches SurfaceAttributes and the Unpack* functions in shaders/common.slang.
struct SurfaceAttributes {
  uint32_t normal = 0;   // Octahedral unit vector, two snorm16.
  uint32_t tangent = 0;  // Octahedral unit vector, two 15-bit; bit 30: negative handedness.
  glm::vec2 texCoord{0};
};
static_assert(sizeof(SurfaceAttributes) == 16);
constexpr size_t kSurfacePositionBytes = sizeof(glm::vec3);

namespace detail {
// Octahedral mapping of a direction to [-1, 1]^2. A zero vector maps to +Z.
inline glm::vec2 OctEncode(glm::vec3 v) {
  const float sum = std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
  if (!(sum > 0)) return glm::vec2(0);
  v /= sum;
  glm::vec2 p(v.x, v.y);
  if (v.z < 0)
    p = (1.f - glm::abs(glm::vec2(p.y, p.x))) *
        glm::vec2(p.x >= 0 ? 1.f : -1.f, p.y >= 0 ? 1.f : -1.f);
  return p;
}
inline glm::vec3 OctDecode(glm::vec2 e) {
  glm::vec3 v(e.x, e.y, 1.f - std::abs(e.x) - std::abs(e.y));
  const float t = std::max(-v.z, 0.f);
  v.x += v.x >= 0 ? -t : t;
  v.y += v.y >= 0 ? -t : t;
  return glm::normalize(v);
}
}  // namespace detail

inline uint32_t PackNormal(const glm::vec3& normal) {
  const glm::vec2 e = detail::OctEncode(normal);
  auto snorm = [](float x) {
    return uint32_t(uint16_t(int16_t(std::lround(std::clamp(x, -1.f, 1.f) * 32767.f))));
  };
  return snorm(e.x) | snorm(e.y) << 16;
}
inline glm::vec3 UnpackNormal(uint32_t packed) {
  auto snorm = [](uint32_t bits) {
    return std::max(float(int16_t(uint16_t(bits))) / 32767.f, -1.f);
  };
  return detail::OctDecode({snorm(packed), snorm(packed >> 16)});
}
// Each 15-bit component stores round(x * 16383) + 16383, so 0 and ±1 are exact.
inline uint32_t PackTangent(const glm::vec4& tangent) {
  const glm::vec2 e = detail::OctEncode(glm::vec3(tangent));
  auto quantize = [](float x) {
    return uint32_t(std::lround(std::clamp(x, -1.f, 1.f) * 16383.f) + 16383);
  };
  return quantize(e.x) | quantize(e.y) << 15 | (tangent.w < 0 ? 1u << 30 : 0u);
}
inline glm::vec4 UnpackTangent(uint32_t packed) {
  auto value = [](uint32_t bits) {
    return std::clamp((float(bits & 0x7fff) - 16383.f) / 16383.f, -1.f, 1.f);
  };
  return glm::vec4(detail::OctDecode({value(packed), value(packed >> 15)}),
                   packed & 1u << 30 ? -1.f : 1.f);
}
}  // namespace whzengine
