#pragma once

#include <array>
#include <functional>
#include <glm/glm.hpp>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "core/Context.h"

namespace whzengine {
// These records are independent of asset format, window system and host API.
struct TextureBinding {
  std::string file, uvName = "st", wrapS = "repeat", wrapT = "repeat";
  glm::vec4 scale{1}, bias{0}, fallback{1};
  bool connected = false, srgb = false;
  int channel = -1;
};
struct SurfaceMaterial {
  uint64_t revision = 0;
  glm::vec3 diffuse{.18f}, emissive{0};
  float roughness = .5f, metallic = 0, opacity = 1, opacityThreshold = 0;
  std::array<TextureBinding, 6> textures;
  bool supported = false;
};
struct RenderGeometry {
  std::shared_ptr<const void> owner;
  std::span<const glm::vec3> points, normals, cornerNormals;
  std::span<const glm::vec4> tangents, cornerTangents;
  std::span<const uint32_t> indices;
  std::span<const int> triangleFaces;
  std::map<std::string, std::span<const glm::vec2>> cornerUvs;
};
struct RenderMesh {
  std::shared_ptr<const RenderGeometry> geometry;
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
  glm::vec3 color{1}, ambientColor{.03f, .12f, .24f};
  float intensity = 1, exposure = 0;
  float innerAngle = .523599f, outerAngle = 1.22173f;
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
};
struct DecodedImage {
  int width = 1, height = 1;
  bool floatingPoint = false;
  std::vector<unsigned char> bytes;
  std::vector<float> floats;
  double readMs = 0, convertMs = 0;
};
struct ImageProvider {
  std::function<DecodedImage(const TextureBinding&, int)> decode;
  std::function<size_t(const TextureBinding&)> estimate;
  size_t concurrency = 1;
};
struct ExternalImageDesc {
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent2D extent{};
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};
struct FrameRequest {
  std::array<ExternalImageDesc, 4> outputs;  // color, depth, prim ID, instance ID
  glm::mat4 view{1}, projection{1};
  // An explicit previous view overrides engine history (e.g. offline frame evaluation).
  glm::mat4 previousView{1};
  bool hasPreviousView = false;
  std::string cameraId, primaryLightId;
  glm::vec3 camera{0};
  glm::vec4 clearColor{0};
  float clearDepth = 1;
  int clearPrimId = -1, clearInstanceId = -1;
  bool enableCulling = true, enableSSAO = false, enableShadows = false;
  bool enableCameraLight = true;
  // Convert scene distances to the lighting model's meter convention.
  // The native example uses millimeter coordinates; Hydra supplies its own scale.
  float lightDistanceScale = .001f;
  // Host-specific filtering is resolved before recording; no geometry changes.
  std::set<std::string> visibleMeshes, visibleCurves;
};
struct PickHit {
  std::string object;
  int primId = 0, instanceId = -1, elementIndex = -1;
  glm::vec3 position{0}, normal{0};
  float distance = 0;
};
// Native host handoff, also used by the standalone example and engine tests.
void TransitionExternalImage(whzcore::Context& context, VkCommandBuffer command,
                             const ExternalImageDesc& image, VkImageLayout next);
}  // namespace whzengine
