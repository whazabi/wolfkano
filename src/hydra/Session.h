#pragma once

#include <pxr/base/gf/vec2i.h>
#include <pxr/base/tf/staticTokens.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/sdf/path.h>

#include <array>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <map>
#include <memory>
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

namespace whzengine::material {
struct MaterialSource;
}

PXR_NAMESPACE_OPEN_SCOPE

#define HD_WOLFI_RENDER_SETTINGS_TOKENS (wolfi)

TF_DECLARE_PUBLIC_TOKENS(HdWolfiRenderSettingsTokens, HD_WOLFI_API,
                         HD_WOLFI_RENDER_SETTINGS_TOKENS);

// A material: its network as a MaterialX document, which the engine
// generates a shader for, and constants the engine draws until that shader
// is compiled (or for good when conversion or generation fails).
struct HdWolfiMaterialData {
  uint64_t revision = 0;
  glm::vec3 diffuse{0.18f}, emissive{0.0f};
  float roughness = 0.5f, metallic = 0.0f, opacity = 1.0f;
  float opacityThreshold = 0.0f;
  std::shared_ptr<const whzengine::material::MaterialSource> mtlx;
  // False without a surface shader: meshes then use their displayColor.
  bool supported = false;
};
struct HdWolfiLightData {
  TfToken type;
  glm::mat4 transform{1.0f};
  glm::vec3 color{1.0f};
  float intensity = 1.0f, exposure = 0.0f;
  float coneAngle = 180.0f, coneSoftness = 0.0f;
  // Emitter radius in scene units, or a distant light's angular diameter in degrees.
  float size = 0.0f;
  std::string textureFile;  // Dome latlong image
  bool visible = true;
};
struct HdWolfiSubsetData {
  SdfPath materialPath;
  std::shared_ptr<const std::vector<int>> faces;
  uint64_t revision = 0;
};
struct HdWolfiMeshGeometry {
  std::vector<glm::vec3> points;
  std::vector<glm::vec3> normals;
  std::vector<uint32_t> indices;
  // Triangle-corner attributes preserve face-varying seams.
  std::vector<int> triangleFaces;
  std::vector<glm::vec3> cornerNormals;
  std::map<TfToken, std::vector<glm::vec2>> cornerUvs;
  glm::vec3 localCenter{0.0f};
};
// Static linear-blend skinning inputs of a mesh, per rest point.
struct HdWolfiSkinData {
  // (joint index, weight) pairs, influencesPerPoint per point, or one shared set
  // when constantInfluences.
  std::vector<glm::vec2> influences;
  int influencesPerPoint = 0;
  bool constantInfluences = false;
  glm::mat4 geomBindTransform{1.0f};
  // Blend shape offsets (xyz, w = shape index) and each point's [begin, end) range.
  std::vector<glm::vec4> blendShapeOffsets;
  std::vector<glm::ivec2> blendShapeOffsetRanges;
  // Joints with a nonzero weight, for posed bounds.
  std::vector<uint32_t> joints;
  // Largest displacement any blend shape combination with weights in [-1, 1]
  // can add to a point.
  float blendShapeReach = 0.0f;
};
// Per-frame skinning inputs: joint matrices map rest points to prim-local space.
struct HdWolfiSkinPose {
  std::vector<glm::mat4> joints;
  std::vector<float> blendShapeWeights;
};
struct HdWolfiMeshData {
  std::shared_ptr<const HdWolfiMeshGeometry> geometry;
  // Set for meshes skinned by the GPU; geometry then holds the rest pose.
  std::shared_ptr<const HdWolfiSkinData> skin;
  std::shared_ptr<const HdWolfiSkinPose> pose;
  uint64_t revision = 0;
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

struct HdWolfiCurveGeometry {
  std::vector<glm::vec3> points;
  std::vector<int> curveVertexCounts;
  std::vector<glm::vec3> colors;
};
struct HdWolfiCurveData {
  std::shared_ptr<const HdWolfiCurveGeometry> geometry;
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
  uint64_t lightingVersion = 0;
  uint64_t meshVersion = 0, materialVersion = 0, subsetVersion = 0;
  // Bumped by transform-only mesh updates, which keep mesh revisions.
  uint64_t transformVersion = 0;
  // Bumped by skinning pose updates, which keep mesh revisions.
  uint64_t poseVersion = 0;
};

// Renderer-owned scene state populated solely from Hydra 2.0 data sources.
class HD_WOLFI_API HdWolfiSession final {
 public:
  HdWolfiSession() = default;

  uint64_t UpsertMesh(const SdfPath& id, HdWolfiMeshData mesh);
  // Update only a mesh's transform. Returns false when the caller must upsert
  // instead (unknown mesh, or instancers that expand prototype transforms).
  bool UpdateMeshTransform(const SdfPath& id, const glm::mat4& transform);
  // Update only a skinned mesh's pose. Returns false when the caller must upsert.
  bool UpdateMeshPose(const SdfPath& id, std::shared_ptr<const HdWolfiSkinPose> pose);
  void RemoveMesh(const SdfPath& id, uint64_t registration = 0);
  uint64_t UpsertCurve(const SdfPath& id, HdWolfiCurveData curve);
  void RemoveCurve(const SdfPath& id, uint64_t registration = 0);
  uint64_t UpsertCamera(const SdfPath& id, HdWolfiCameraData camera);
  void RemoveCamera(const SdfPath& id, uint64_t registration = 0);
  uint64_t UpsertRenderSettings(const SdfPath& id, HdWolfiRenderSettingsData settings);
  void RemoveRenderSettings(const SdfPath& id, uint64_t registration = 0);
  uint64_t UpsertInstancer(const SdfPath& id, HdWolfiInstancerData instancer);
  void RemoveInstancer(const SdfPath& id, uint64_t registration = 0);

  uint64_t UpsertSubset(const SdfPath&, HdWolfiSubsetData);
  void RemoveSubset(const SdfPath& id, uint64_t registration = 0);
  uint64_t UpsertMaterial(const SdfPath&, HdWolfiMaterialData);
  void RemoveMaterial(const SdfPath& id, uint64_t registration = 0);
  uint64_t UpsertLight(const SdfPath&, HdWolfiLightData);
  void RemoveLight(const SdfPath& id, uint64_t registration = 0);

  // Expensive prim work deferred from scene index notices. RunQueuedSyncs runs
  // it in parallel before the next snapshot. Queuing a key again keeps one entry;
  // a prim cancels its entry when it is destroyed.
  void QueueSync(const void* key, std::function<void()> work);
  void CancelSync(const void* key);
  void RunQueuedSyncs();

  HdWolfiSceneSnapshot GetSceneSnapshot() const;
  SdfPath GetRprimPathFromPrimId(int primId) const;
  void UpdateRenderStats(VtDictionary* stats) const;
  void MarkRendererSynced(uint64_t version);
  uint64_t GetSceneVersion() const;

 private:
  enum class PrimKind {
    Mesh,
    Curve,
    Camera,
    RenderSettings,
    Instancer,
    Subset,
    Material,
    Light
  };
  bool _UnregisterLocked(PrimKind, const SdfPath&, uint64_t registration);
  std::map<std::pair<PrimKind, SdfPath>, uint64_t> _registrations;
  uint64_t _nextRegistration = 0;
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
  uint64_t _lightingVersion = 0;
  uint64_t _meshVersion = 0, _materialVersion = 0, _subsetVersion = 0;
  uint64_t _transformVersion = 0;
  uint64_t _poseVersion = 0;
  mutable uint64_t _expandedMeshVersion = ~uint64_t(0);
  mutable std::map<SdfPath, HdWolfiMeshData> _expandedMeshes;
  uint64_t _lastRendererSyncVersion = 0;
  mutable std::mutex _queueMutex;
  std::map<const void*, std::function<void()>> _queuedSyncs;
  int64_t _queuedSyncRuns = 0;
  double _queuedSyncMs = 0;
};

PXR_NAMESPACE_CLOSE_SCOPE
