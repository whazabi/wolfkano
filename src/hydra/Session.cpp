#include "Session.h"

#include <pxr/base/tf/diagnostic.h>
#include <pxr/base/tf/pyLock.h>
#include <pxr/base/work/loops.h>

#include <chrono>

PXR_NAMESPACE_OPEN_SCOPE

TF_DEFINE_PUBLIC_TOKENS(HdWolfiRenderSettingsTokens, HD_WOLFI_RENDER_SETTINGS_TOKENS);

uint64_t HdWolfiSession::UpsertMesh(const SdfPath& id, HdWolfiMeshData mesh) {
  std::lock_guard lock(_mutex);
  auto it = _meshPrimIds.find(id);
  if (it == _meshPrimIds.end()) {
    const int primId = static_cast<int>(_primIdToPath.size());
    it = _meshPrimIds.emplace(id, primId).first;
    _primIdToPath.push_back(id);
  }
  mesh.primId = it->second;
  mesh.sourcePath = id;
  mesh.revision = _sceneVersion + 1;
  _meshes[id] = std::move(mesh);
  ++_meshVersion;
  _BumpSceneVersionLocked();
  return _registrations[{PrimKind::Mesh, id}] = ++_nextRegistration;
}

void HdWolfiSession::QueueSync(const void* key, std::function<void()> work) {
  std::lock_guard lock(_queueMutex);
  _queuedSyncs[key] = std::move(work);
}

void HdWolfiSession::CancelSync(const void* key) {
  std::lock_guard lock(_queueMutex);
  _queuedSyncs.erase(key);
}

void HdWolfiSession::RunQueuedSyncs() {
  std::vector<std::function<void()>> work;
  {
    std::lock_guard lock(_queueMutex);
    if (_queuedSyncs.empty()) return;
    work.reserve(_queuedSyncs.size());
    for (auto& [key, job] : _queuedSyncs) work.push_back(std::move(job));
    _queuedSyncs.clear();
  }
  const auto start = std::chrono::steady_clock::now();
  // Prim syncs read thread-safe Hydra data sources and publish under _mutex.
  TF_PY_ALLOW_THREADS_IN_SCOPE();
  WorkParallelForN(work.size(), [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      try {
        work[i]();
      } catch (const std::exception& error) {
        TF_RUNTIME_ERROR("HdWolfi prim sync failed: %s", error.what());
      }
    }
  }, 1);
  std::lock_guard lock(_queueMutex);
  _queuedSyncRuns += static_cast<int64_t>(work.size());
  _queuedSyncMs += std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - start)
                       .count();
}

bool HdWolfiSession::UpdateMeshTransform(const SdfPath& id, const glm::mat4& transform) {
  std::lock_guard lock(_mutex);
  const auto it = _meshes.find(id);
  if (it == _meshes.end() || !_instancers.empty()) return false;
  it->second.transform = transform;
  ++_transformVersion;
  _BumpSceneVersionLocked();
  return true;
}

bool HdWolfiSession::UpdateMeshPose(const SdfPath& id,
                                    std::shared_ptr<const HdWolfiSkinPose> pose) {
  std::lock_guard lock(_mutex);
  const auto it = _meshes.find(id);
  if (it == _meshes.end() || !it->second.skin || !_instancers.empty()) return false;
  it->second.pose = std::move(pose);
  ++_poseVersion;
  _BumpSceneVersionLocked();
  return true;
}

void HdWolfiSession::RemoveMesh(const SdfPath& id, uint64_t registration) {
  std::lock_guard lock(_mutex);
  if (!_UnregisterLocked(PrimKind::Mesh, id, registration)) return;
  if (_meshes.erase(id) == 0) {
    return;
  }
  ++_meshVersion;
  if (const auto it = _meshPrimIds.find(id); it != _meshPrimIds.end()) {
    if (it->second >= 0 && static_cast<size_t>(it->second) < _primIdToPath.size()) {
      _primIdToPath[it->second] = SdfPath();
    }
    _meshPrimIds.erase(it);
  }
  _BumpSceneVersionLocked();
}

uint64_t HdWolfiSession::UpsertCurve(const SdfPath& id, HdWolfiCurveData curve) {
  std::lock_guard lock(_mutex);
  _curves[id] = std::move(curve);
  _BumpSceneVersionLocked();
  return _registrations[{PrimKind::Curve, id}] = ++_nextRegistration;
}

void HdWolfiSession::RemoveCurve(const SdfPath& id, uint64_t registration) {
  std::lock_guard lock(_mutex);
  if (!_UnregisterLocked(PrimKind::Curve, id, registration)) return;
  if (_curves.erase(id)) {
    _BumpSceneVersionLocked();
  }
}

uint64_t HdWolfiSession::UpsertCamera(const SdfPath& id, HdWolfiCameraData camera) {
  std::lock_guard lock(_mutex);
  _cameras[id] = std::move(camera);
  if (_activeCamera.IsEmpty()) {
    _activeCamera = id;
  }
  _BumpSceneVersionLocked();
  return _registrations[{PrimKind::Camera, id}] = ++_nextRegistration;
}

void HdWolfiSession::RemoveCamera(const SdfPath& id, uint64_t registration) {
  std::lock_guard lock(_mutex);
  if (!_UnregisterLocked(PrimKind::Camera, id, registration)) return;
  if (!_cameras.erase(id)) {
    return;
  }
  if (_activeCamera == id) {
    _activeCamera = SdfPath();
    _ChooseFallbackActiveCameraLocked();
  }
  _BumpSceneVersionLocked();
}

uint64_t HdWolfiSession::UpsertRenderSettings(const SdfPath& id,
                                              HdWolfiRenderSettingsData settings) {
  std::lock_guard lock(_mutex);
  _renderSettings[id] = std::move(settings);
  _BumpSceneVersionLocked();
  return _registrations[{PrimKind::RenderSettings, id}] = ++_nextRegistration;
}

void HdWolfiSession::RemoveRenderSettings(const SdfPath& id, uint64_t registration) {
  std::lock_guard lock(_mutex);
  if (!_UnregisterLocked(PrimKind::RenderSettings, id, registration)) return;
  if (_renderSettings.erase(id)) {
    _BumpSceneVersionLocked();
  }
}

uint64_t HdWolfiSession::UpsertInstancer(const SdfPath& id,
                                         HdWolfiInstancerData instancer) {
  std::lock_guard lock(_mutex);
  _instancers[id] = std::move(instancer);
  ++_meshVersion;
  _BumpSceneVersionLocked();
  return _registrations[{PrimKind::Instancer, id}] = ++_nextRegistration;
}

void HdWolfiSession::RemoveInstancer(const SdfPath& id, uint64_t registration) {
  std::lock_guard lock(_mutex);
  if (!_UnregisterLocked(PrimKind::Instancer, id, registration)) return;
  if (_instancers.erase(id)) {
    ++_meshVersion;
    _BumpSceneVersionLocked();
  }
}

uint64_t HdWolfiSession::UpsertSubset(const SdfPath& id, HdWolfiSubsetData data) {
  std::lock_guard lock(_mutex);
  ++_subsetVersion;
  data.revision = _sceneVersion + 1;
  _subsets[id] = std::move(data);
  _BumpSceneVersionLocked();
  return _registrations[{PrimKind::Subset, id}] = ++_nextRegistration;
}
void HdWolfiSession::RemoveSubset(const SdfPath& id, uint64_t registration) {
  std::lock_guard lock(_mutex);
  if (!_UnregisterLocked(PrimKind::Subset, id, registration)) return;
  if (_subsets.erase(id)) {
    ++_subsetVersion;
    _BumpSceneVersionLocked();
  }
}
uint64_t HdWolfiSession::UpsertMaterial(const SdfPath& id, HdWolfiMaterialData data) {
  std::lock_guard lock(_mutex);
  data.revision = _sceneVersion + 1;
  _materials[id] = std::move(data);
  ++_materialVersion;
  _BumpSceneVersionLocked();
  return _registrations[{PrimKind::Material, id}] = ++_nextRegistration;
}
void HdWolfiSession::RemoveMaterial(const SdfPath& id, uint64_t registration) {
  std::lock_guard lock(_mutex);
  if (!_UnregisterLocked(PrimKind::Material, id, registration)) return;
  if (_materials.erase(id)) {
    ++_materialVersion;
    _BumpSceneVersionLocked();
  }
}
uint64_t HdWolfiSession::UpsertLight(const SdfPath& id, HdWolfiLightData data) {
  std::lock_guard lock(_mutex);
  _lights[id] = std::move(data);
  ++_lightingVersion;
  _BumpSceneVersionLocked();
  return _registrations[{PrimKind::Light, id}] = ++_nextRegistration;
}
void HdWolfiSession::RemoveLight(const SdfPath& id, uint64_t registration) {
  std::lock_guard lock(_mutex);
  if (!_UnregisterLocked(PrimKind::Light, id, registration)) return;
  if (_lights.erase(id)) {
    ++_lightingVersion;
    _BumpSceneVersionLocked();
  }
}

HdWolfiSceneSnapshot HdWolfiSession::GetSceneSnapshot() const {
  std::lock_guard lock(_mutex);
  HdWolfiSceneSnapshot result;
  result.subsets = _subsets;
  result.materials = _materials;
  result.lights = _lights;
  if (_instancers.empty()) {
    _expandedMeshes.clear();
    result.meshes = _meshes;
  } else {
    if (_expandedMeshVersion != _meshVersion) {
      _expandedMeshes = _meshes;
      _AppendInstancedMeshesLocked(&_expandedMeshes);
      _expandedMeshVersion = _meshVersion;
    }
    result.meshes = _expandedMeshes;
  }
  result.curves = _curves;
  result.cameras = _cameras;
  result.activeCamera = _activeCamera;
  result.activeRenderSettings = _GetActiveRenderSettingsLocked();
  result.sceneVersion = _sceneVersion;
  result.lightingVersion = _lightingVersion;
  result.meshVersion = _meshVersion;
  result.materialVersion = _materialVersion;
  result.subsetVersion = _subsetVersion;
  result.transformVersion = _transformVersion;
  result.poseVersion = _poseVersion;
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
  {
    std::lock_guard queueLock(_queueMutex);
    (*stats)["wolfiPrimSyncs"] = VtValue(_queuedSyncRuns);
    (*stats)["wolfiPrimSyncMs"] = VtValue(_queuedSyncMs);
  }
}

void HdWolfiSession::MarkRendererSynced(uint64_t version) {
  std::lock_guard lock(_mutex);
  _lastRendererSyncVersion = version;
}

uint64_t HdWolfiSession::GetSceneVersion() const {
  std::lock_guard lock(_mutex);
  return _sceneVersion;
}

bool HdWolfiSession::_UnregisterLocked(PrimKind kind, const SdfPath& id,
                                       uint64_t registration) {
  const auto it = _registrations.find({kind, id});
  if (registration && (it == _registrations.end() || it->second != registration))
    return false;
  if (it != _registrations.end()) _registrations.erase(it);
  return true;
}

void HdWolfiSession::_BumpSceneVersionLocked() { ++_sceneVersion; }

void HdWolfiSession::_ChooseFallbackActiveCameraLocked() {
  if (_activeCamera.IsEmpty() && !_cameras.empty()) {
    _activeCamera = _cameras.begin()->first;
  }
}

std::optional<HdWolfiRenderSettingsData> HdWolfiSession::_GetActiveRenderSettingsLocked()
    const {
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
          copy.revision = _sceneVersion;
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
