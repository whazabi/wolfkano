#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_DEFINE_PUBLIC_TOKENS(HdWolfiRenderSettingsTokens,
                        HD_WOLFI_RENDER_SETTINGS_TOKENS);

HdWolfiSession::HdWolfiSession(HdRenderSettingsMap settingsMap)
    : _settingsMap(std::move(settingsMap)) {}

void HdWolfiSession::UpsertMesh(const SdfPath& id, HdWolfiMeshData mesh) {
  std::lock_guard<std::mutex> lock(_mutex);
  _meshes[id] = std::move(mesh);
  _BumpSceneVersionLocked();
}

void HdWolfiSession::RemoveMesh(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (_meshes.erase(id) > 0) {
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

void HdWolfiSession::SetActiveCamera(const SdfPath& id) {
  std::lock_guard<std::mutex> lock(_mutex);
  if (id.IsEmpty() || _cameras.find(id) != _cameras.end()) {
    _activeCamera = id;
    _BumpSceneVersionLocked();
  }
}

HdWolfiSceneSnapshot HdWolfiSession::GetSceneSnapshot() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return HdWolfiSceneSnapshot{_meshes, _materials, _cameras, _lights, _activeCamera,
                              _sceneVersion};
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

PXR_NAMESPACE_CLOSE_SCOPE
