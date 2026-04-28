#pragma once

#include <glm/glm.hpp>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/tf/staticTokens.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/base/vt/array.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/usd/sdf/path.h>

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

#define HD_WOLFI_RENDER_SETTINGS_TOKENS \
  (wolfi)                              \
  (enableLighting)                     \
  (maxLights)                          \
  (enableAmbientOcclusion)

TF_DECLARE_PUBLIC_TOKENS(HdWolfiRenderSettingsTokens, HD_WOLFI_API,
                         HD_WOLFI_RENDER_SETTINGS_TOKENS);

struct HdWolfiMeshData {
  std::vector<glm::vec3> points;
  std::vector<glm::vec3> normals;
  std::vector<glm::vec2> texcoords;
  std::vector<uint32_t> indices;
  glm::mat4 transform{1.0f};
  glm::vec3 minAabb{0.0f};
  glm::vec3 maxAabb{0.0f};
  SdfPath materialId;
  bool doubleSided = false;
  int primId = 0;
};

struct HdWolfiMaterialData {
  TfTokenVector renderContexts;
  TfToken terminal;
  std::string surfaceNodeIdentifier;
};

struct HdWolfiCameraData {
  glm::mat4 transform{1.0f};
  TfToken projection;
  float horizontalAperture = 20.955f;
  float verticalAperture = 15.2908f;
  float focalLength = 50.0f;
  glm::vec2 clippingRange{0.1f, 1000000.0f};
};

struct HdWolfiLightData {
  TfToken type;
  glm::mat4 transform{1.0f};
  glm::vec3 color{1.0f, 1.0f, 1.0f};
  float intensity = 1.0f;
  float exposure = 0.0f;
  bool diffuse = true;
  bool specular = true;
};

struct HdWolfiRenderSettingsData {
  GfVec2i resolution{0, 0};
  SdfPath cameraPath;
  bool active = false;
  VtDictionary namespacedSettings;
  TfTokenVector includedPurposes;
  TfTokenVector materialBindingPurposes;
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
  std::map<SdfPath, HdWolfiMaterialData> materials;
  std::map<SdfPath, HdWolfiCameraData> cameras;
  std::map<SdfPath, HdWolfiLightData> lights;
  SdfPath activeCamera;
  std::optional<HdWolfiRenderSettingsData> activeRenderSettings;
  uint64_t sceneVersion = 0;
};

class HdWolfiSession final : public HdRenderParam {
 public:
  explicit HdWolfiSession(HdRenderSettingsMap settingsMap = {});
  ~HdWolfiSession() override = default;

  void UpsertMesh(const SdfPath& id, HdWolfiMeshData mesh);
  void RemoveMesh(const SdfPath& id);

  void UpsertMaterial(const SdfPath& id, HdWolfiMaterialData material);
  void RemoveMaterial(const SdfPath& id);

  void UpsertCamera(const SdfPath& id, HdWolfiCameraData camera);
  void RemoveCamera(const SdfPath& id);

  void UpsertLight(const SdfPath& id, HdWolfiLightData light);
  void RemoveLight(const SdfPath& id);

  void UpsertRenderSettings(const SdfPath& id, HdWolfiRenderSettingsData renderSettings);
  void RemoveRenderSettings(const SdfPath& id);
  std::optional<HdWolfiRenderSettingsData> GetActiveRenderSettings() const;

  void UpsertInstancer(const SdfPath& id, HdWolfiInstancerData instancer);
  void RemoveInstancer(const SdfPath& id);

  void SetActiveCamera(const SdfPath& id);
  SdfPath GetRprimPathFromPrimId(int primId) const;

  HdWolfiSceneSnapshot GetSceneSnapshot() const;
  void UpdateRenderStats(VtDictionary& stats) const;

  void BeginRender();
  void EndRender();
  void StopRender(bool blocking = true);

  bool IsRendering() const;
  bool IsValid() const override;

  uint64_t GetSceneVersion() const;
  void MarkRendererSynced(uint64_t version);

 private:
  void _BumpSceneVersionLocked();
  void _ChooseFallbackActiveCameraLocked();
  std::optional<HdWolfiRenderSettingsData> _GetActiveRenderSettingsLocked() const;
  void _AppendInstancedMeshesLocked(std::map<SdfPath, HdWolfiMeshData>* meshes) const;

  mutable std::mutex _mutex;
  HdRenderSettingsMap _settingsMap;
  std::map<SdfPath, HdWolfiMeshData> _meshes;
  std::map<SdfPath, HdWolfiMaterialData> _materials;
  std::map<SdfPath, HdWolfiCameraData> _cameras;
  std::map<SdfPath, HdWolfiLightData> _lights;
  std::map<SdfPath, HdWolfiRenderSettingsData> _renderSettings;
  std::map<SdfPath, HdWolfiInstancerData> _instancers;
  std::map<SdfPath, int> _meshPrimIds;
  std::vector<SdfPath> _primIdToPath{SdfPath()};
  SdfPath _activeCamera;
  uint64_t _sceneVersion = 0;
  uint64_t _lastRendererSyncVersion = 0;
  bool _isRendering = false;
};

PXR_NAMESPACE_CLOSE_SCOPE
