#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include "core/Utils.h"

namespace whzengine {

// The mesh examples and deferred renderer upload these records directly to shaders.
struct Vertex {
  glm::vec3 position;
  glm::vec3 normal = glm::vec3();
  glm::vec4 tangent = glm::vec4();
  glm::vec2 texCoord = glm::vec2();
  glm::vec2 texCoord1 = glm::vec2();
  int32_t material;

  uint32_t _padding;  // for 16 byte alignment

  void applyTransform(const glm::mat4& m) {
    auto newPos = m * glm::vec4(position, 1.0f);
    position = glm::vec3(newPos.x, newPos.y, newPos.z);
    glm::mat3 normalMatrix = glm::inverseTranspose(glm::mat3(m));
    normal = normalMatrix * normal;
    tangent = glm::inverseTranspose(m) * tangent;
  }
};
static_assert(sizeof(Vertex) == 64 && offsetof(Vertex, material) == 56);

struct LineVertex {
  glm::vec3 position;
  glm::vec3 color;
};

struct Material {
  int32_t baseColorTextureId = -1;
  int32_t baseColorSamplerId = -1;
  int32_t metallicRoughnessTextureId = -1;
  int32_t metallicRoughnessSamplerId = -1;
  int32_t normalTextureId = -1;
  int32_t normalSamplerId = -1;
  int32_t emissiveTextureId = -1;
  int32_t emissiveSamplerId = -1;
  float metallicFactor = 1.0f;
  float roughnessFactor = 1.0f;
  glm::vec2 padding;
  glm::vec4 baseColor;
};
static_assert(sizeof(Material) == 64 && offsetof(Material, metallicFactor) == 32 &&
              offsetof(Material, baseColor) == 48);

struct IndirectDrawAndMeshData {
  VkDrawIndexedIndirectCommand command;
  uint32_t meshIndex;
  int32_t materialIndex;
};
static_assert(sizeof(IndirectDrawAndMeshData) == 28 &&
              offsetof(IndirectDrawAndMeshData, meshIndex) == 20 &&
              offsetof(IndirectDrawAndMeshData, materialIndex) == 24);

// Object-to-world transform of one draw, indexed by its meshIndex. Batches keep
// object-space vertices, so moving an object rewrites only this record.
struct DrawTransform {
  glm::mat4 model{1};
  glm::mat4 normal{1};                 // Inverse transpose of the upper 3x3
  glm::vec4 handedness{1, 0, 0, 0};   // x: -1 for mirroring transforms
};
static_assert(sizeof(DrawTransform) == 144);
inline DrawTransform MakeDrawTransform(const glm::mat4& model) {
  const glm::mat3 linear(model);
  return {model, glm::mat4(glm::inverseTranspose(linear)),
          glm::vec4(glm::determinant(linear) < 0 ? -1.f : 1.f, 0, 0, 0)};
}
}  // namespace whzengine
