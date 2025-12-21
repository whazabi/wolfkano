
#include "RenderDelegate.h"

#include <pxr/base/tf/type.h>
#include <pxr/imaging/hd/rendererPlugin.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>

#include "Instancer.h"

PXR_NAMESPACE_OPEN_SCOPE

#if HD_API_VERSION >= 71
TF_DEFINE_ENV_SETTING(HD_WOLFI_ENABLE_PARALLEL_PRIM_SYNC, true,
                      "Enables parallel prim Sync for supported prim types");
static bool _enableParallelPrimSync = TfGetEnvSetting(HD_WOLFI_ENABLE_PARALLEL_PRIM_SYNC);
#endif

const TfTokenVector HdWolfiRenderDelegate::SUPPORTED_RPRIM_TYPES = {
    HdPrimTypeTokens->mesh,
};

const TfTokenVector HdWolfiRenderDelegate::SUPPORTED_SPRIM_TYPES = {
    HdPrimTypeTokens->camera,         HdPrimTypeTokens->material,
    HdPrimTypeTokens->light,          HdPrimTypeTokens->sphereLight,
    HdPrimTypeTokens->extComputation,
};

const TfTokenVector HdWolfiRenderDelegate::SUPPORTED_BPRIM_TYPES = {
    HdPrimTypeTokens->renderBuffer,
};

HdWolfiRenderDelegate::HdWolfiRenderDelegate()
    : HdRenderDelegate(HdRenderSettingsMap()),
      _renderParam(std::make_shared<HdWolfikanoRenderer>()) {
  if (_renderParam->IsValid()) {
    _Initialize();
  }
}

HdWolfiRenderDelegate::HdWolfiRenderDelegate(HdRenderSettingsMap const& settingsMap)
    : HdRenderDelegate(settingsMap),
      _renderParam(std::make_shared<HdWolfikanoRenderer>()) {
  if (_renderParam->IsValid()) {
    _Initialize();
  }
}

bool HdWolfiRenderDelegate::IsInteractive() const {
  return GetRenderSetting<bool>(HdRenderSettingsTokens->enableInteractive, true);
}

void HdWolfiRenderDelegate::_Initialize() {
  // Prepare list of render settings descriptors
  _settingDescriptors.reserve(3);
  _settingDescriptors[0] = {"Enable Scene Lighting",
                            HdWolfiRenderSttingsTokens->enableLighting,
                            VtValue(HdWolfiConfig::GetInstance().useLighting)};
  _settingDescriptors[1] = {"Maximum number of lights",
                            HdWolfiRenderSttingsTokens->maxLights,
                            VtValue(HdWolfiConfig::GetInstance().maxLights)};
  _settingDescriptors[2] = {"Enable Ambient Occlusion",
                            HdWolfiRenderSttingsTokens->enableAmbientOcclusion,
                            VtValue(HdWolfiConfig::GetInstance().enableSSAO)};

  _PopulateDefaultSettings(_settingDescriptors);
}

HdWolfiRenderDelegate::~HdWolfiRenderDelegate() = default;

////////////////////////////////////////////////////////////////////////////
///
/// Hydra 2.0 API
///
////////////////////////////////////////////////////////////////////////////

void HdWolfiRenderDelegate::SetTerminalSceneIndex(
    const HdSceneIndexBaseRefPtr& terminalSceneIndex) {
  if (terminalSceneIndex) {
    if (!_wolfiSceneIndex) {
      _wolfiSceneIndex =
          std::make_unique<HdWolfiSceneIndex>(terminalSceneIndex, _renderParam.get());
    }
  }
}

HdRenderPassSharedPtr HdWolfiRenderDelegate::CreateRenderPass(
    HdRenderIndex* index, HdRprimCollection const& collection) {
  if (!_renderPass) {
    _renderPass = std::make_shared<HdWolfiRenderPass>(index, collection, _renderParam);
  }
  return _renderPass;
}

HdRenderSettingsMap HdWolfiRenderDelegate::GetRenderSettingsMap() const {
  return _settingsMap;
}

HdRenderSettingDescriptorList HdWolfiRenderDelegate::GetRenderSettingDescriptors() const {
  return _settingDescriptors;
}

VtDictionary HdWolfiRenderDelegate::GetRenderStats() const {
  VtDictionary stats;
  _renderParam->UpdateRenderStats(stats);
  return stats;
}

void HdWolfiRenderDelegate::CommitResources(HdChangeTracker* tracker) {
  // Do nothing
}

TfTokenVector const& HdWolfiRenderDelegate::GetSupportedRprimTypes() const {
  return SUPPORTED_RPRIM_TYPES;
}

TfTokenVector const& HdWolfiRenderDelegate::GetSupportedSprimTypes() const {
  return SUPPORTED_SPRIM_TYPES;
}

TfTokenVector const& HdWolfiRenderDelegate::GetSupportedBprimTypes() const {
  return SUPPORTED_BPRIM_TYPES;
}

HdRprim* HdWolfiRenderDelegate::CreateRprim(TfToken const& typeId,
                                            SdfPath const& rprimId) {
  // We accept the prim creation to satisfy the host, but the object does nothing.
  // The actual data loading happens in the Observers (SetTerminalSceneIndex).
  return new nullptr;
}

void HdWolfiRenderDelegate::DestroyRprim(HdRprim* rPrim) { delete rPrim; }

HdSprim* HdWolfiRenderDelegate::CreateSprim(TfToken const& typeId,
                                            SdfPath const& sprimId) {
  // We accept the prim creation to satisfy the host, but the object does nothing.
  // The actual data loading happens in the Observers (SetTerminalSceneIndex).
  return nullptr;
}

HdSprim* HdWolfiRenderDelegate::CreateFallbackSprim(TfToken const& typeId) {
  // For fallback sprims, create objects with an empty scene path.
  // They'll use default values and won't be updated by a scene delegate.
  return nullptr;
}

void HdWolfiRenderDelegate::DestroySprim(HdSprim* sprim) { delete sprim; }

HdBprim* HdWolfiRenderDelegate::CreateBprim(TfToken const& typeId,
                                            SdfPath const& bprimId) {
  // We accept the prim creation to satisfy the host, but the object does nothing.
  // The actual data loading happens in the Observers (SetTerminalSceneIndex).
  return nullptr;
}

HdBprim* HdWolfiRenderDelegate::CreateFallbackBprim(TfToken const& typeId) {
  return nullptr;
}

void HdWolfiRenderDelegate::DestroyBprim(HdBprim* bPrim) { delete bPrim; }

// -----------------------------------------------------------------------------
// Stubs (Required by Base Class but unused in Hydra 2.0)
// -----------------------------------------------------------------------------

HdResourceRegistrySharedPtr HdWolfiRenderDelegate::GetResourceRegistry() const {
  return nullptr;
}

HdInstancer* HdWolfiRenderDelegate::CreateInstancer(HdSceneDelegate*, SdfPath const&) {
  return nullptr;
}
void HdWolfiRenderDelegate::DestroyInstancer(HdInstancer*) {}

HdRenderParam* HdWolfiRenderDelegate::GetRenderParam() const {
  return _renderParam.get();
}

HdAovDescriptor HdWolfiRenderDelegate::GetDefaultAovDescriptor(
    TfToken const& name) const {
  if (name == HdAovTokens->color) {
    return HdAovDescriptor(HdFormatFloat32Vec4, false, VtValue(GfVec4f(0.0f)));
  } else if (name == HdAovTokens->depth) {
    return HdAovDescriptor(HdFormatFloat32, false, VtValue(1.0f));
  }
  return HdAovDescriptor(HdFormatFloat32Vec3, false, VtValue(GfVec3f(0.0f)));
}

TfToken HdWolfiRenderDelegate::GetMaterialBindingPurpose() const {
  return HdTokens->full;
}

TfTokenVector HdWolfiRenderDelegate::GetMaterialRenderContexts() const {
  return {_tokens->wolfi};
#endif
}

TfTokenVector HdWolfiRenderDelegate::GetRenderSettingsNamespaces() const {
  return {_tokens->wolfi};
}

#if HD_API_VERSION >= 60
HdContainerDataSourceHandle HdWolfiRenderDelegate::GetCapabilities() const {
  static const HdContainerDataSourceHandle result =
      HdRenderCapabilitiesSchema::Builder()
          .SetMotionBlur(HdRetainedTypedSampledDataSource<bool>::New(false))
          .Build();
  return result;
}
#endif

void HdWolfiRenderDelegate::SetRenderSetting(TfToken const& key, VtValue const& value) {
  HdRenderDelegate::SetRenderSetting(key, value);
}

bool HdWolfiRenderDelegate::IsStopSupported() const {
  if (IsInteractive()) {
    return true;
  }
  return false;
}

bool HdWolfiRenderDelegate::IsStopped() const {
  if (IsInteractive()) {
    return !_renderParam->IsRendering();
  }
  return true;
}

bool HdWolfiRenderDelegate::Stop(bool blocking) {
  if (IsInteractive()) {
    _renderParam->StopRender(blocking);
    return !_renderParam->IsRendering();
  }
  return true;
}

bool HdWolfiRenderDelegate::Restart() {
  if (IsInteractive()) {
    // Next call into HdPrman_RenderPass::_Execute will do a StartRender
    _renderParam->sceneVersion++;
    return true;
  }
  return false;
}

bool HdWolfiRenderDelegate::Pause() {
  if (IsInteractive()) {
    _renderParam->StopRender();
  }
  return true;
}

bool HdWolfiRenderDelegate::Resume() {
  if (IsInteractive()) {
    // Indicate that render should start
    // at next HdxPrman_RenderPass::_Execute
    if (!_renderParam->IsRendering()) {
      _renderParam->sceneVersion++;
    }
  }
  return true;
}

HdRenderIndex* HdWolfiRenderDelegate::GetRenderIndex() const {
  if (_renderPass) {
    return _renderPass->GetRenderIndex();
  }
  return nullptr;
}

void HdWolfiRenderDelegate::Update() {
  if (_wolfiSceneIndex) {
    _wolfiSceneIndex->Update();
  } else {
    TF_CODING_ERROR("Invalid factory scene index observer.");
    return;
  }
}

PXR_NAMESPACE_CLOSE_SCOPE