#include "Renderer.h"

#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/materialSchema.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/tokens.h>

PXR_NAMESPACE_OPEN_SCOPE

HdRenderer::~HdRenderer() = default;

HdLegacyRenderControlInterface* HdRenderer::GetLegacyRenderControl() { return nullptr; }

HdWolfiRenderer::HdWolfiRenderer(const HdSceneIndexBaseRefPtr& sceneIndex,
                                 HdContainerDataSourceHandle const& rendererCreateArgs)
    : _rendererCreateArgs(rendererCreateArgs),
      _session(std::make_shared<HdWolfiSession>()),
      _sceneIndexObserver(std::make_unique<HdWolfiSceneIndex>(sceneIndex, _session.get())),
      _legacyRenderControl(this) {
  _InitializeSettings();
}

HdWolfiRenderer::~HdWolfiRenderer() = default;

HdLegacyRenderControlInterface* HdWolfiRenderer::GetLegacyRenderControl() {
  return &_legacyRenderControl;
}

void HdWolfiRenderer::UpdateScene() { _sceneIndexObserver->Update(); }

HdRenderSettingDescriptorList HdWolfiRenderer::GetRenderSettingDescriptors() const {
  return _settingDescriptors;
}

VtValue HdWolfiRenderer::GetRenderSetting(const TfToken& key) const {
  const auto it = _settingsMap.find(key);
  return it != _settingsMap.end() ? it->second : VtValue();
}

void HdWolfiRenderer::SetRenderSetting(const TfToken& key, VtValue const& value) {
  _settingsMap[key] = value;
}

TfToken HdWolfiRenderer::GetMaterialBindingPurpose() const { return HdTokens->full; }

TfTokenVector HdWolfiRenderer::GetMaterialRenderContexts() const {
  return {HdWolfiRenderSettingsTokens->wolfi, HdMaterialSchemaTokens->universalRenderContext};
}

TfTokenVector HdWolfiRenderer::GetRenderSettingsNamespaces() const {
  return {HdWolfiRenderSettingsTokens->wolfi};
}

VtDictionary HdWolfiRenderer::GetRenderStats() const {
  VtDictionary stats;
  _session->UpdateRenderStats(stats);
  return stats;
}

bool HdWolfiRenderer::IsPauseSupported() const { return true; }

bool HdWolfiRenderer::Pause() {
  _session->StopRender();
  return true;
}

bool HdWolfiRenderer::Resume() { return true; }

bool HdWolfiRenderer::IsStopSupported() const { return true; }

bool HdWolfiRenderer::Stop(bool blocking) {
  _session->StopRender(blocking);
  return true;
}

bool HdWolfiRenderer::Restart() { return true; }

void HdWolfiRenderer::_InitializeSettings() {
  _settingDescriptors = {
      {"Enable Scene Lighting", HdWolfiRenderSettingsTokens->enableLighting, VtValue(true)},
      {"Maximum number of lights", HdWolfiRenderSettingsTokens->maxLights, VtValue(16)},
      {"Enable Ambient Occlusion", HdWolfiRenderSettingsTokens->enableAmbientOcclusion,
       VtValue(true)},
  };

  for (const HdRenderSettingDescriptor& descriptor : _settingDescriptors) {
    _settingsMap[descriptor.key] = descriptor.defaultValue;
  }
}

HdAovDescriptor HdWolfiRenderer::_GetDefaultAovDescriptor(const TfToken& name) const {
  if (name == HdAovTokens->color) {
    return HdAovDescriptor(HdFormatFloat32Vec4, false, VtValue(GfVec4f(0.0f)));
  }
  if (name == HdAovTokens->depth) {
    return HdAovDescriptor(HdFormatFloat32, false, VtValue(1.0f));
  }
  return HdAovDescriptor(HdFormatUNorm8Vec4, false, VtValue(GfVec4f(0.0f)));
}

HdWolfiRenderer::LegacyRenderControl::LegacyRenderControl(HdWolfiRenderer* renderer)
    : _renderer(renderer) {}

void HdWolfiRenderer::LegacyRenderControl::Execute(const SdfPathVector&) {
  _renderer->UpdateScene();
  const HdWolfiSceneSnapshot snapshot = _renderer->_session->GetSceneSnapshot();
  _renderer->_session->BeginRender();
  _renderer->_session->MarkRendererSynced(snapshot.sceneVersion);
  _renderer->_session->EndRender();
}

bool HdWolfiRenderer::LegacyRenderControl::AreTasksConverged(const SdfPathVector&) const {
  return true;
}

bool HdWolfiRenderer::LegacyRenderControl::GetTaskContextData(const TfToken& name,
                                                              VtValue* data) const {
  if (!data) {
    return false;
  }
  const auto it = _taskContext.find(name);
  if (it == _taskContext.end()) {
    return false;
  }
  *data = it->second;
  return true;
}

void HdWolfiRenderer::LegacyRenderControl::SetTaskContextData(const TfToken& name,
                                                              const VtValue& data) {
  _taskContext[name] = data;
}

HdAovDescriptor HdWolfiRenderer::LegacyRenderControl::GetDefaultAovDescriptor(
    const TfToken& name) const {
  return _renderer->_GetDefaultAovDescriptor(name);
}

HdRenderBuffer* HdWolfiRenderer::LegacyRenderControl::GetRenderBuffer(const SdfPath&) const {
  return nullptr;
}

HdRenderSettingDescriptorList
HdWolfiRenderer::LegacyRenderControl::GetRenderSettingDescriptors() const {
  return _renderer->GetRenderSettingDescriptors();
}

VtValue HdWolfiRenderer::LegacyRenderControl::GetRenderSetting(const TfToken& name) const {
  return _renderer->GetRenderSetting(name);
}

void HdWolfiRenderer::LegacyRenderControl::SetRenderSetting(const TfToken& name,
                                                            VtValue const& value) {
  _renderer->SetRenderSetting(name, value);
}

HdCommandDescriptors HdWolfiRenderer::LegacyRenderControl::GetCommandDescriptors() { return {}; }

bool HdWolfiRenderer::LegacyRenderControl::InvokeCommand(TfToken const&,
                                                         const HdCommandArgs&) {
  return false;
}

bool HdWolfiRenderer::LegacyRenderControl::IsPauseSupported() const {
  return _renderer->IsPauseSupported();
}

bool HdWolfiRenderer::LegacyRenderControl::Pause() { return _renderer->Pause(); }

bool HdWolfiRenderer::LegacyRenderControl::Resume() { return _renderer->Resume(); }

bool HdWolfiRenderer::LegacyRenderControl::IsStopSupported() const {
  return _renderer->IsStopSupported();
}

bool HdWolfiRenderer::LegacyRenderControl::Stop(bool blocking) {
  return _renderer->Stop(blocking);
}

bool HdWolfiRenderer::LegacyRenderControl::Restart() { return _renderer->Restart(); }

TfToken HdWolfiRenderer::LegacyRenderControl::GetMaterialBindingPurpose() const {
  return _renderer->GetMaterialBindingPurpose();
}

TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetMaterialRenderContexts() const {
  return _renderer->GetMaterialRenderContexts();
}

TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetRenderSettingsNamespaces() const {
  return _renderer->GetRenderSettingsNamespaces();
}

bool HdWolfiRenderer::LegacyRenderControl::IsPrimvarFilteringNeeded() const { return false; }

TfTokenVector HdWolfiRenderer::LegacyRenderControl::GetShaderSourceTypes() const { return {}; }

bool HdWolfiRenderer::LegacyRenderControl::IsCoordSysSupported() const { return false; }

bool HdWolfiRenderer::LegacyRenderControl::RequiresStormTasks() const { return false; }

VtDictionary HdWolfiRenderer::LegacyRenderControl::GetRenderStats() {
  return _renderer->GetRenderStats();
}

SdfPath HdWolfiRenderer::LegacyRenderControl::GetRprimPathFromPrimId(int) { return SdfPath(); }

PXR_NAMESPACE_CLOSE_SCOPE
