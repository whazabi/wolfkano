#pragma once

#include <glm/glm.hpp>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/tf/staticTokens.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/sdf/path.h>

#include <array>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#if defined(hdWolfi_EXPORTS)
#define HD_WOLFI_API __declspec(dllexport)
#else
#define HD_WOLFI_API __declspec(dllimport)
#endif
#else
#define HD_WOLFI_API
#endif

PXR_NAMESPACE_OPEN_SCOPE

#define HD_WOLFI_RENDER_SETTINGS_TOKENS (wolfi)

TF_DECLARE_PUBLIC_TOKENS(HdWolfiRenderSettingsTokens, HD_WOLFI_API,
                         HD_WOLFI_RENDER_SETTINGS_TOKENS);

// Slots: diffuse, roughness, metallic, normal, emissive, opacity.
struct HdWolfiTextureData {
  std::string file;
  TfToken uvName{ "st" }, wrapS{ "repeat" }, wrapT{ "repeat" };
  glm::vec4 scale{1.0f}, bias{0.0f}, fallback{1.0f};
  bool connected = false;
  bool srgb = false;
  int channel = -1; // -1 RGB; 0..3 scalar output
};
struct HdWolfiMaterialData {
  glm::vec3 diffuse{0.18f}, emissive{0.0f};
  float roughness = 0.5f, metallic = 0.0f, opacity = 1.0f;
  float opacityThreshold = 0.0f;
  std::array<HdWolfiTextureData, 6> textures;
  bool supported = false;
};
struct HdWolfiLightData {
  TfToken type;
  glm::mat4 transform{1.0f};
  glm::vec3 color{1.0f};
  float intensity = 1.0f, exposure = 0.0f;
  bool visible = true;
};
struct HdWolfiSubsetData {
  SdfPath materialPath;
  std::vector<int> faces;
};
struct HdWolfiMeshData {
  std::vector<glm::vec3> points;
  std::vector<glm::vec3> normals;
  std::vector<uint32_t> indices;
  // Triangle-corner attributes preserve face-varying seams.
  std::vector<int> triangleFaces;
  std::vector<glm::vec3> cornerNormals;
  std::map<TfToken, std::vector<glm::vec2>> cornerUvs;
  SdfPath materialPath;
  glm::mat4 transform{1.0f};
  glm::vec3 displayColor{0.72f, 0.74f, 0.78f};
  SdfPath sourcePath;
  SdfPath instancerPath;
  TfToken purpose;
  bool doubleSided = false;
  bool visible = true;
  bool selected = false;
  int primId = 0;
  int instanceId = -1;
};

struct HdWolfiCurveData {
  std::vector<glm::vec3> points;
  std::vector<int> curveVertexCounts;
  std::vector<glm::vec3> colors;
  glm::mat4 transform{1.0f};
  TfToken purpose;
  float width = 1.0f;
  bool visible = true;
};

struct HdWolfiCameraData {
  glm::mat4 transform{1.0f};
  TfToken projection;
  float horizontalAperture = 20.955f;
  float verticalAperture = 15.2908f;
  float focalLength = 50.0f;
  glm::vec2 clippingRange{0.1f, 1000000.0f};
};

struct HdWolfiRenderSettingsData {
  GfVec2i resolution{0, 0};
  SdfPath cameraPath;
  bool active = false;
  VtDictionary namespacedSettings;
};

struct HdWolfiInstancerData {
  std::vector<SdfPath> prototypes;
  std::vector<std::vector<int>> instanceIndices;
  std::vector<glm::mat4> instanceTransforms;
  VtArray<bool> mask;
  glm::mat4 transform{1.0f};
};

struct HdWolfiSceneSnapshot {
  std::map<SdfPath, HdWolfiMeshData> meshes;
  std::map<SdfPath, HdWolfiCurveData> curves;
  std::map<SdfPath, HdWolfiCameraData> cameras;
  std::map<SdfPath, HdWolfiSubsetData> subsets;
  std::map<SdfPath, HdWolfiMaterialData> materials;
  std::map<SdfPath, HdWolfiLightData> lights;
  SdfPath activeCamera;
  std::optional<HdWolfiRenderSettingsData> activeRenderSettings;
  uint64_t sceneVersion = 0;
};

// Renderer-owned scene state populated solely from Hydra 2.0 data sources.
class HdWolfiSession final {
 public:
  HdWolfiSession() = default;

  void UpsertMesh(const SdfPath& id, HdWolfiMeshData mesh);
  void RemoveMesh(const SdfPath& id);
  void UpsertCurve(const SdfPath& id, HdWolfiCurveData curve);
  void RemoveCurve(const SdfPath& id);
  void UpsertCamera(const SdfPath& id, HdWolfiCameraData camera);
  void RemoveCamera(const SdfPath& id);
  void UpsertRenderSettings(const SdfPath& id, HdWolfiRenderSettingsData settings);
  void RemoveRenderSettings(const SdfPath& id);
  void UpsertInstancer(const SdfPath& id, HdWolfiInstancerData instancer);
  void RemoveInstancer(const SdfPath& id);

  void UpsertSubset(const SdfPath&, HdWolfiSubsetData);
  void RemoveSubset(const SdfPath&);
  void UpsertMaterial(const SdfPath&, HdWolfiMaterialData);
  void RemoveMaterial(const SdfPath&);
  void UpsertLight(const SdfPath&, HdWolfiLightData);
  void RemoveLight(const SdfPath&);

  HdWolfiSceneSnapshot GetSceneSnapshot() const;
  SdfPath GetRprimPathFromPrimId(int primId) const;
  void UpdateRenderStats(VtDictionary* stats) const;
  void MarkRendererSynced(uint64_t version);
  uint64_t GetSceneVersion() const;

 private:
  void _BumpSceneVersionLocked();
  void _ChooseFallbackActiveCameraLocked();
  std::optional<HdWolfiRenderSettingsData> _GetActiveRenderSettingsLocked() const;
  void _AppendInstancedMeshesLocked(std::map<SdfPath, HdWolfiMeshData>* meshes) const;

  mutable std::mutex _mutex;
  std::map<SdfPath, HdWolfiMeshData> _meshes;
  std::map<SdfPath, HdWolfiSubsetData> _subsets;
  std::map<SdfPath, HdWolfiMaterialData> _materials;
  std::map<SdfPath, HdWolfiLightData> _lights;
  std::map<SdfPath, HdWolfiCurveData> _curves;
  std::map<SdfPath, HdWolfiCameraData> _cameras;
  std::map<SdfPath, HdWolfiRenderSettingsData> _renderSettings;
  std::map<SdfPath, HdWolfiInstancerData> _instancers;
  std::map<SdfPath, int> _meshPrimIds;
  std::vector<SdfPath> _primIdToPath{SdfPath()};
  SdfPath _activeCamera;
  uint64_t _sceneVersion = 0;
  uint64_t _lastRendererSyncVersion = 0;
};

PXR_NAMESPACE_CLOSE_SCOPE
