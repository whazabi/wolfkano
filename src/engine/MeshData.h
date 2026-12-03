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

// Draw record of the deferred renderer (SurfaceDrawCommand in common.slang).
// A batch's commands are sorted by bin, one bin per G-buffer shader, and each
// bin is drawn with its own pipeline. meshIndex is the draw's slot in the
// per-draw arrays (transforms, bounds, picking IDs) and survives sorting and
// culling; materialIndex is the material record's byte offset / 16, or -1.
struct SurfaceDrawCommand {
  VkDrawIndexedIndirectCommand command;
  uint32_t meshIndex;
  int32_t materialIndex;
  uint32_t bin;
};
static_assert(sizeof(SurfaceDrawCommand) == 32 &&
              offsetof(SurfaceDrawCommand, meshIndex) == 20 &&
              offsetof(SurfaceDrawCommand, materialIndex) == 24 &&
              offsetof(SurfaceDrawCommand, bin) == 28);

// A material record is this header followed by its shader's parameter block,
// both 16-byte aligned (MaterialHeader in common.slang). The header holds the
// constants every shader understands, so a material still draws plausibly
// with the default shader while its own shader compiles.
inline constexpr uint32_t kMaterialRecordAlignment = 16;
// MaterialHeader::flags. GeneratedParams: the parameter block belongs to a
// generated shader, so the default shader draws the header constants only.
inline constexpr uint32_t kMaterialFlagGeneratedParams = 1u << 0;
// ShadowMasked: the material may be partly transparent (MaterialInstance::
// masked), so shadow maps evaluate its opacity instead of drawing it opaque.
inline constexpr uint32_t kMaterialFlagShadowMasked = 1u << 1;
struct MaterialHeader {
  glm::vec4 baseColor{1};  // rgb; a: opacity
  glm::vec4 emission{0};   // rgb; a: metallic
  float roughness = .5f;
  uint32_t flags = 0;
  uint32_t shaderKey = 0;    // Low bits of the shader key, for debugging
  uint32_t paramOffset = 0;  // Byte offset of the parameter block in the buffer
  glm::uvec4 reserved{0};
};
static_assert(sizeof(MaterialHeader) == 64 && offsetof(MaterialHeader, roughness) == 32 &&
              offsetof(MaterialHeader, paramOffset) == 44);

// Parameter block of the default G-buffer shader (gbuffer.slang): batch-local
// texture indices (-1: none) and sampler-table indices (SamplerTable.h).
struct DefaultMaterialParams {
  enum Slot { BaseColor, MetallicRoughness, Normal, Emissive, SlotCount };
  glm::ivec4 textures{-1};
  glm::uvec4 samplers{0};
};
static_assert(sizeof(DefaultMaterialParams) == 32);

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
