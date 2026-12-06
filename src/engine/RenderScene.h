#pragma once

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "MeshData.h"

namespace whzengine {
namespace material {
struct MaterialSource;
}
// These records are independent of asset format, window system and host API.
struct TextureBinding {
  std::string file, uvName = "st", wrapS = "repeat", wrapT = "repeat";
  glm::vec4 scale{1}, bias{0}, fallback{1};
  bool connected = false, srgb = false;
  int channel = -1;
};
// Scene material whose texture bindings are resolved into GPU material records.
struct SurfaceMaterial {
  uint64_t revision = 0;
  // diffuse multiplies the base color texture (textures[0]) when one is bound,
  // as glTF's baseColorFactor does. Sources whose texture replaces the
  // constant (UsdPreviewSurface) pass 1.
  glm::vec3 diffuse{.18f}, emissive{0};
  float roughness = .5f, metallic = 0, opacity = 1, opacityThreshold = 0;
  std::array<TextureBinding, 6> textures;
  bool supported = false;
  // A MaterialX material (material/MaterialSource.h): the renderer generates
  // and compiles its shader and draws it with the constants above (diffuse,
  // emissive, metallic, roughness, opacity) until the shader is ready, or
  // for good when generation or compilation fails. Replace the pointer to
  // publish an edit; bump revision with it.
  std::shared_ptr<const material::MaterialSource> mtlx;
};
struct RenderGeometry {
  std::shared_ptr<const void> owner;
  std::span<const glm::vec3> points, normals, cornerNormals;
  std::span<const glm::vec4> tangents, cornerTangents;
  std::span<const uint32_t> indices;
  std::span<const int> triangleFaces;
  std::map<std::string, std::span<const glm::vec2>> cornerUvs;
  // Interleaved alternative to points, normals and tangents.
  // Corner attributes take precedence. Vertex texCoord supplies the default "st" UVs.
  std::span<const Vertex> vertices;

  const glm::vec3& point(uint32_t index) const {
    return vertices.empty() ? points[index] : vertices[index].position;
  }
};
std::shared_ptr<const RenderGeometry> MakeRenderGeometry(std::vector<Vertex> vertices,
                                                         std::vector<uint32_t> indices);
// Linear-blend skinning inputs of a mesh, per rest point of its geometry.
struct RenderSkin {
  std::shared_ptr<const void> owner;
  // (joint, weight) pairs: influencesPerPoint per point, or one shared set when
  // constantInfluences. Zero influences leave points at rest (plus blend shapes).
  std::span<const glm::vec2> influences;
  int influencesPerPoint = 0;
  bool constantInfluences = false;
  // Offsets (xyz, w = shape index) and each point's [begin, end) offset range.
  std::span<const glm::vec4> blendShapeOffsets;
  std::span<const glm::ivec2> blendShapeOffsetRanges;
  std::span<const uint32_t> joints;  // Joints with nonzero weight.
  float blendShapeReach = 0;         // Bound on blend shape displacement.
};
// Pose of a skinned mesh: joint matrices from rest to object space.
struct RenderPose {
  std::shared_ptr<const void> owner;
  std::span<const glm::mat4> joints;
  std::span<const float> blendShapeWeights;
};
struct RenderMesh {
  std::shared_ptr<const RenderGeometry> geometry;
  // Skinned meshes keep their rest pose in geometry; the GPU applies pose.
  std::shared_ptr<const RenderSkin> skin;
  RenderPose pose;
  uint64_t revision = 0;
  std::string material, source;
  glm::mat4 transform{1};
  glm::vec3 displayColor{.72f, .74f, .78f};
  bool visible = true, selected = false;
  int primId = 0, instanceId = -1;
};
struct RenderSubset {
  std::string material;
  std::shared_ptr<const std::vector<int>> faces;
  uint64_t revision = 0;
};
struct RenderLight {
  enum Type { Directional, Point, Dome, Spot } type = Point;
  glm::mat4 transform{1}, shadowViewProjection{1};
  glm::vec3 color{1},
      ambientColor{0.00719f, 0.00854f, 0.01341f};  // ambientColor{.03f, .12f, .24f};
  float intensity = 1, exposure = 0;
  float innerAngle = .523599f, outerAngle = 1.22173f;
  // Emitter size for soft shadows: the radius in scene units for point and spot
  // lights, the angular diameter in radians for directional lights. Zero is a
  // point emitter, which PCSS renders like PCF.
  float size = 0;
  // Dome latlong image. Without a file the dome is uniformly white, tinted by color.
  TextureBinding texture;
  bool visible = true;
};
struct RenderCurve {
  std::shared_ptr<const void> owner;
  std::span<const glm::vec3> points, colors;
  std::span<const int> counts;
  glm::mat4 transform{1};
  bool visible = true;
};
struct RenderScene {
  std::map<std::string, RenderMesh> meshes;
  std::map<std::string, RenderSubset> subsets;
  std::map<std::string, SurfaceMaterial> materials;
  std::map<std::string, RenderLight> lights;
  std::map<std::string, RenderCurve> curves;
  uint64_t sceneVersion = 0, meshVersion = 0, materialVersion = 0, subsetVersion = 0,
           lightingVersion = 0;
  // Bumped when only mesh transforms changed. Mesh revisions stay the same, so the
  // renderer updates per-draw transforms without rebuilding geometry or batches.
  uint64_t transformVersion = 0;
  // Bumped when only skinning poses changed, like transformVersion.
  uint64_t poseVersion = 0;
};
}  // namespace whzengine
