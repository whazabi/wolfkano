#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_DEFINE_PUBLIC_TOKENS(HdWolfiRenderSettingsTokens,
                        HD_WOLFI_RENDER_SETTINGS_TOKENS);

void HdWolfiSession::UpsertMesh(const SdfPath& id, HdWolfiMeshData mesh) {
  std::lock_guard lock(_mutex);
  auto it = _meshPrimIds.find(id);
  if (it == _meshPrimIds.end()) {
    const int primId = static_cast<int>(_primIdToPath.size());
    it = _meshPrimIds.emplace(id, primId).first;
    _primIdToPath.push_back(id);
  }
  mesh.primId = it->second;
  mesh.sourcePath = id;
  _meshes[id] = std::move(mesh);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveMesh(const SdfPath& id) {
  std::lock_guard lock(_mutex);
  if (_meshes.erase(id) == 0) {
    return;
  }
  if (const auto it = _meshPrimIds.find(id); it != _meshPrimIds.end()) {
    if (it->second >= 0 && static_cast<size_t>(it->second) < _primIdToPath.size()) {
      _primIdToPath[it->second] = SdfPath();
    }
    _meshPrimIds.erase(it);
  }
  _BumpSceneVersionLocked();
}

void HdWolfiSession::UpsertCurve(const SdfPath& id, HdWolfiCurveData curve) {
  std::lock_guard lock(_mutex);
  _curves[id] = std::move(curve);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveCurve(const SdfPath& id) {
  std::lock_guard lock(_mutex);
  if (_curves.erase(id)) {
    _BumpSceneVersionLocked();
  }
}

void HdWolfiSession::UpsertCamera(const SdfPath& id, HdWolfiCameraData camera) {
  std::lock_guard lock(_mutex);
  _cameras[id] = std::move(camera);
  if (_activeCamera.IsEmpty()) {
    _activeCamera = id;
  }
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveCamera(const SdfPath& id) {
  std::lock_guard lock(_mutex);
  if (!_cameras.erase(id)) {
    return;
  }
  if (_activeCamera == id) {
    _activeCamera = SdfPath();
    _ChooseFallbackActiveCameraLocked();
  }
  _BumpSceneVersionLocked();
}

void HdWolfiSession::UpsertRenderSettings(const SdfPath& id,
                                          HdWolfiRenderSettingsData settings) {
  std::lock_guard lock(_mutex);
  _renderSettings[id] = std::move(settings);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveRenderSettings(const SdfPath& id) {
  std::lock_guard lock(_mutex);
  if (_renderSettings.erase(id)) {
    _BumpSceneVersionLocked();
  }
}

void HdWolfiSession::UpsertInstancer(const SdfPath& id,
                                     HdWolfiInstancerData instancer) {
  std::lock_guard lock(_mutex);
  _instancers[id] = std::move(instancer);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveInstancer(const SdfPath& id) {
  std::lock_guard lock(_mutex);
  if (_instancers.erase(id)) {
    _BumpSceneVersionLocked();
  }
}

void HdWolfiSession::UpsertSubset(const SdfPath& id, HdWolfiSubsetData data) {
  std::lock_guard lock(_mutex); _subsets[id]=std::move(data); _BumpSceneVersionLocked();
}
void HdWolfiSession::RemoveSubset(const SdfPath& id) {
  std::lock_guard lock(_mutex); if(_subsets.erase(id)) _BumpSceneVersionLocked();
}
void HdWolfiSession::UpsertMaterial(const SdfPath& id, HdWolfiMaterialData data) {
  std::lock_guard lock(_mutex);
  _materials[id] = std::move(data);
  _BumpSceneVersionLocked();
}
void HdWolfiSession::RemoveMaterial(const SdfPath& id) {
  std::lock_guard lock(_mutex);
  if (_materials.erase(id)) _BumpSceneVersionLocked();
}
void HdWolfiSession::UpsertLight(const SdfPath& id, HdWolfiLightData data) {
  std::lock_guard lock(_mutex);
  _lights[id] = std::move(data);
  _BumpSceneVersionLocked();
}
void HdWolfiSession::RemoveLight(const SdfPath& id) {
  std::lock_guard lock(_mutex);
  if (_lights.erase(id)) _BumpSceneVersionLocked();
}

HdWolfiSceneSnapshot HdWolfiSession::GetSceneSnapshot() const {
  std::lock_guard lock(_mutex);
  HdWolfiSceneSnapshot result;
  result.subsets = _subsets;
  result.materials = _materials;
  result.lights = _lights;
  result.meshes = _meshes;
  _AppendInstancedMeshesLocked(&result.meshes);
  result.curves = _curves;
  result.cameras = _cameras;
  result.activeCamera = _activeCamera;
  result.activeRenderSettings = _GetActiveRenderSettingsLocked();
  result.sceneVersion = _sceneVersion;
  return result;
}

SdfPath HdWolfiSession::GetRprimPathFromPrimId(int primId) const {
  std::lock_guard lock(_mutex);
  if (primId <= 0 || static_cast<size_t>(primId) >= _primIdToPath.size()) {
    return {};
  }
  return _primIdToPath[primId];
}

void HdWolfiSession::UpdateRenderStats(VtDictionary* stats) const {
  if (!stats) {
    return;
  }
  std::lock_guard lock(_mutex);
  (*stats)["wolfiSceneVersion"] = VtValue(static_cast<int64_t>(_sceneVersion));
  (*stats)["wolfiLastRendererSyncVersion"] =
      VtValue(static_cast<int64_t>(_lastRendererSyncVersion));
  (*stats)["wolfiMaterials"] = VtValue(static_cast<int>(_materials.size()));
  (*stats)["wolfiLights"] = VtValue(static_cast<int>(_lights.size()));
  (*stats)["wolfiMeshes"] = VtValue(static_cast<int>(_meshes.size()));
  (*stats)["wolfiCurves"] = VtValue(static_cast<int>(_curves.size()));
  (*stats)["wolfiCameras"] = VtValue(static_cast<int>(_cameras.size()));
  (*stats)["wolfiInstancers"] = VtValue(static_cast<int>(_instancers.size()));
}

void HdWolfiSession::MarkRendererSynced(uint64_t version) {
  std::lock_guard lock(_mutex);
  _lastRendererSyncVersion = version;
}

uint64_t HdWolfiSession::GetSceneVersion() const {
  std::lock_guard lock(_mutex);
  return _sceneVersion;
}

void HdWolfiSession::_BumpSceneVersionLocked() { ++_sceneVersion; }

void HdWolfiSession::_ChooseFallbackActiveCameraLocked() {
  if (_activeCamera.IsEmpty() && !_cameras.empty()) {
    _activeCamera = _cameras.begin()->first;
  }
}

std::optional<HdWolfiRenderSettingsData>
HdWolfiSession::_GetActiveRenderSettingsLocked() const {
  for (const auto& [path, settings] : _renderSettings) {
    if (settings.active) {
      return settings;
    }
  }
  return _renderSettings.empty() ? std::nullopt
                                 : std::optional(_renderSettings.begin()->second);
}

void HdWolfiSession::_AppendInstancedMeshesLocked(
    std::map<SdfPath, HdWolfiMeshData>* meshes) const {
  for (const auto& [instancerPath, instancer] : _instancers) {
    for (size_t prototypeIndex = 0; prototypeIndex < instancer.prototypes.size();
         ++prototypeIndex) {
      const SdfPath& prototype = instancer.prototypes[prototypeIndex];
      std::vector<int> indices;
      if (prototypeIndex < instancer.instanceIndices.size()) {
        indices = instancer.instanceIndices[prototypeIndex];
      }
      if (indices.empty()) {
        for (size_t i = 0; i < instancer.instanceTransforms.size(); ++i) {
          indices.push_back(static_cast<int>(i));
        }
      }

      for (const int instanceIndex : indices) {
        if (instanceIndex < 0 ||
            (!instancer.mask.empty() &&
             static_cast<size_t>(instanceIndex) < instancer.mask.size() &&
             !instancer.mask[instanceIndex])) {
          continue;
        }
        const glm::mat4 instanceTransform =
            static_cast<size_t>(instanceIndex) < instancer.instanceTransforms.size()
                ? instancer.instanceTransforms[instanceIndex]
                : glm::mat4(1.0f);

        size_t child = 0;
        for (const auto& [meshPath, mesh] : _meshes) {
          if (meshPath != prototype && !meshPath.HasPrefix(prototype)) {
            continue;
          }
          HdWolfiMeshData copy = mesh;
          copy.transform = instancer.transform * instanceTransform * mesh.transform;
          copy.instancerPath = instancerPath;
          copy.instanceId = instanceIndex;
          const TfToken name("instance_" + std::to_string(prototypeIndex) + "_" +
                             std::to_string(instanceIndex) + "_" +
                             std::to_string(child++));
          (*meshes)[instancerPath.AppendChild(name)] = std::move(copy);
        }
      }
    }
  }
}

PXR_NAMESPACE_CLOSE_SCOPE
