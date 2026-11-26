#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <memory>
#include <vector>

#include "core/Utils.h"

namespace whzengine {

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
// The bindless shaders load this record directly from a storage buffer.
static_assert(sizeof(Vertex) == 64 && offsetof(Vertex, material) == 56);

// LineVertex: Smaller struct for curves
struct LineVertex {
  glm::vec3 position;
  glm::vec3 color;
};

struct Mesh {
  std::vector<Vertex> vertices = {};
  std::vector<uint32_t> indices = {};
  glm::vec3 minAABB = glm::vec3(999999, 999999, 999999);
  glm::vec3 maxAABB = glm::vec3(-999999, -999999, -999999);
  glm::vec3 extents;
  glm::vec3 center;
  int32_t material = -1;
};

struct Material {
  int baseColorTextureId = -1;
  int baseColorSamplerId = -1;
  int metallicRoughnessTextureId = -1;
  int metallicRoughnessSamplerId = -1;
  int normalTextureId = -1;
  int normalSamplerId = -1;
  int emissiveTextureId = -1;
  int emissiveSamplerId = -1;
  float metallicFactor = 1.0;
  float roughnessFactor = 1.0;
  glm::vec2 padding;
  glm::vec4 baseColor;
};

struct stbTexture {
  stbTexture(const std::vector<uint8_t>& imageData, bool useFloat = false);
  stbTexture(const std::vector<char>& imageData, bool useFloat = false);
  stbTexture(unsigned char* data, int width, int height, int channels);
  ~stbTexture();
  void* data = nullptr;
  int width = 0;
  int height = 0;
  int channels = 0;
};

struct IndirectDrawAndMeshData {
  VkDrawIndexedIndirectCommand command;

  uint32_t meshIndex;
  uint32_t materialIndex;
};

struct Model {
  std::vector<Mesh> meshes;
  std::vector<Material> materials;
  std::vector<std::unique_ptr<stbTexture>> textures;

  std::vector<IndirectDrawAndMeshData> indirectDrawDataSet;

  uint32_t verticesSize = 0;
  uint32_t indicesSize = 0;
  uint32_t currIndex = 0;
};
}  // namespace whzengine
