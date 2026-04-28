#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_DEFINE_PUBLIC_TOKENS(HdWolfiRenderSettingsTokens,
                        HD_WOLFI_RENDER_SETTINGS_TOKENS);

HdWolfiSession::HdWolfiSession(HdRenderSettingsMap settingsMap)
    : _settingsMap(std::move(settingsMap)) {}

void HdWolfiSession::UpsertMesh(const SdfPath& id, HdWolfiMeshData mesh) {
  std::lock_guard<std::mutex> lock(_mutex);
  auto primIdIt = _meshPrimIds.find(id);
  if (primIdIt == _meshPrimIds.end()) {
    const int primId = static_cast<int>(_primIdToPath.size());
    primIdIt = _meshPrimIds.emplace(id, primId).first;
    _primIdToPath.push_back(id);
  }
  mesh.primId = primIdIt->second;
  _meshes[id] = std::move(mesh);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveMesh(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_meshes.erase(id) > 0) {
    const auto primIdIt = _meshPrimIds.find(id);
    if (primIdIt != _meshPrimIds.end()) {
      const int primId = primIdIt->second;
      if (primId >= 0 && static_cast<size_t>(primId) < _primIdToPath.size()) {
        _primIdToPath[primId] = SdfPath();
      }
      _meshPrimIds.erase(primIdIt);
    }
    _BumpSceneVersionLocked();
  }
}

void HdWolfiSession::UpsertMaterial(const SdfPath& id, HdWolfiMaterialData material) {
  std::lock_guard<std::mutex> lock(_mutex);
  _materials[id] = std::move(material);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveMaterial(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_materials.erase(id) > 0) {
    _BumpSceneVersionLocked();
  }
}

void HdWolfiSession::UpsertCamera(const SdfPath& id, HdWolfiCameraData camera) {
  std::lock_guard<std::mutex> lock(_mutex);
  _cameras[id] = std::move(camera);
  if (_activeCamera.IsEmpty()) {
    _activeCamera = id;
  }
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveCamera(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_cameras.erase(id) > 0) {
    if (_activeCamera == id) {
      _activeCamera = SdfPath();
      _ChooseFallbackActiveCameraLocked();
    }
    _BumpSceneVersionLocked();
  }
}

void HdWolfiSession::UpsertLight(const SdfPath& id, HdWolfiLightData light) {
  std::lock_guard<std::mutex> lock(_mutex);
  _lights[id] = std::move(light);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveLight(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_lights.erase(id) > 0) {
    _BumpSceneVersionLocked();
  }
}

void HdWolfiSession::UpsertRenderSettings(const SdfPath& id,
                                          HdWolfiRenderSettingsData renderSettings) {
  std::lock_guard<std::mutex> lock(_mutex);
  _renderSettings[id] = std::move(renderSettings);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveRenderSettings(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_renderSettings.erase(id) > 0) {
    _BumpSceneVersionLocked();
  }
}

std::optional<HdWolfiRenderSettingsData> HdWolfiSession::GetActiveRenderSettings() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _GetActiveRenderSettingsLocked();
}

void HdWolfiSession::UpsertInstancer(const SdfPath& id, HdWolfiInstancerData instancer) {
  std::lock_guard<std::mutex> lock(_mutex);
  _instancers[id] = std::move(instancer);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveInstancer(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_instancers.erase(id) > 0) {
    _BumpSceneVersionLocked();
  }
}

void HdWolfiSession::SetActiveCamera(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (id.IsEmpty() || _cameras.find(id) != _cameras.end()) {
    _activeCamera = id;
    _BumpSceneVersionLocked();
  }
}

SdfPath HdWolfiSession::GetRprimPathFromPrimId(int primId) const {
  std::lock_guard<std::mutex> lock(_mutex);
  if (primId < 0 || static_cast<size_t>(primId) >= _primIdToPath.size()) {
    return SdfPath();
  }
  return _primIdToPath[primId];
}

HdWolfiSceneSnapshot HdWolfiSession::GetSceneSnapshot() const {
  std::lock_guard<std::mutex> lock(_mutex);
  std::map<SdfPath, HdWolfiMeshData> meshes = _meshes;
  _AppendInstancedMeshesLocked(&meshes);

  HdWolfiSceneSnapshot snapshot;
  snapshot.meshes = std::move(meshes);
  snapshot.materials = _materials;
  snapshot.cameras = _cameras;
  snapshot.lights = _lights;
  snapshot.activeCamera = _activeCamera;
  snapshot.activeRenderSettings = _GetActiveRenderSettingsLocked();
  snapshot.sceneVersion = _sceneVersion;
  return snapshot;
}

void HdWolfiSession::UpdateRenderStats(VtDictionary& stats) const {
  std::lock_guard<std::mutex> lock(_mutex);
  stats["wolfiSceneVersion"] = VtValue(static_cast<int64_t>(_sceneVersion));
  stats["wolfiLastRendererSyncVersion"] =
      VtValue(static_cast<int64_t>(_lastRendererSyncVersion));
  stats["wolfiMeshes"] = VtValue(static_cast<int>(_meshes.size()));
  stats["wolfiMaterials"] = VtValue(static_cast<int>(_materials.size()));
  stats["wolfiCameras"] = VtValue(static_cast<int>(_cameras.size()));
  stats["wolfiLights"] = VtValue(static_cast<int>(_lights.size()));
  stats["wolfiRenderSettings"] = VtValue(static_cast<int>(_renderSettings.size()));
  stats["wolfiInstancers"] = VtValue(static_cast<int>(_instancers.size()));
  stats["wolfiRendering"] = VtValue(_isRendering);
  stats["wolfiActiveCamera"] = VtValue(_activeCamera.GetString());
}

void HdWolfiSession::BeginRender() {
  std::lock_guard<std::mutex> lock(_mutex);
  _isRendering = true;
  _lastRendererSyncVersion = _sceneVersion;
}

void HdWolfiSession::EndRender() {
  std::lock_guard<std::mutex> lock(_mutex);
  _isRendering = false;
}

void HdWolfiSession::StopRender(bool) {
  std::lock_guard<std::mutex> lock(_mutex);
  _isRendering = false;
}

bool HdWolfiSession::IsRendering() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _isRendering;
}

bool HdWolfiSession::IsValid() const { return true; }

uint64_t HdWolfiSession::GetSceneVersion() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _sceneVersion;
}

void HdWolfiSession::MarkRendererSynced(uint64_t version) {
  std::lock_guard<std::mutex> lock(_mutex);
  _lastRendererSyncVersion = version;
}

void HdWolfiSession::_BumpSceneVersionLocked() { ++_sceneVersion; }

void HdWolfiSession::_ChooseFallbackActiveCameraLocked() {
  if (_activeCamera.IsEmpty() && !_cameras.empty()) {
    _activeCamera = _cameras.begin()->first;
  }
}

std::optional<HdWolfiRenderSettingsData>
HdWolfiSession::_GetActiveRenderSettingsLocked() const {
  for (const auto& [path, renderSettings] : _renderSettings) {
    if (renderSettings.active) {
      return renderSettings;
    }
  }
  if (!_renderSettings.empty()) {
    return _renderSettings.begin()->second;
  }
  return std::nullopt;
}

void HdWolfiSession::_AppendInstancedMeshesLocked(
    std::map<SdfPath, HdWolfiMeshData>* meshes) const {
  if (!meshes) {
    return;
  }

  for (const auto& [instancerPath, instancer] : _instancers) {
    for (size_t protoIndex = 0; protoIndex < instancer.prototypes.size(); ++protoIndex) {
      const SdfPath& prototypePath = instancer.prototypes[protoIndex];
      std::vector<int> indices;
      if (protoIndex < instancer.instanceIndices.size() &&
          !instancer.instanceIndices[protoIndex].empty()) {
        indices = instancer.instanceIndices[protoIndex];
      } else {
        const size_t instanceCount =
            instancer.instanceTransforms.empty() ? 1 : instancer.instanceTransforms.size();
        indices.reserve(instanceCount);
        for (size_t i = 0; i < instanceCount; ++i) {
          indices.push_back(static_cast<int>(i));
        }
      }

      for (const int instanceIndex : indices) {
        if (instanceIndex < 0) {
          continue;
        }
        if (!instancer.mask.empty() &&
            static_cast<size_t>(instanceIndex) < instancer.mask.size() &&
            !instancer.mask[instanceIndex]) {
          continue;
        }

        const glm::mat4 instanceTransform =
            static_cast<size_t>(instanceIndex) < instancer.instanceTransforms.size()
                ? instancer.instanceTransforms[instanceIndex]
                : glm::mat4(1.0f);

        size_t meshIndex = 0;
        for (const auto& [meshPath, mesh] : _meshes) {
          if (meshPath != prototypePath && !meshPath.HasPrefix(prototypePath)) {
            continue;
          }

          HdWolfiMeshData instancedMesh = mesh;
          instancedMesh.transform = instancer.transform * instanceTransform * mesh.transform;

          const std::string childName = "instance_" + std::to_string(protoIndex) + "_" +
                                        std::to_string(instanceIndex) + "_" +
                                        std::to_string(meshIndex++);
          (*meshes)[instancerPath.AppendChild(TfToken(childName))] =
              std::move(instancedMesh);
        }
      }
    }
  }
}

PXR_NAMESPACE_CLOSE_SCOPE
