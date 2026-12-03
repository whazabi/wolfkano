#include "Plugin.h"

#include <pxr/imaging/hd/renderDelegateInfo.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/sceneIndexCreateArgsSchema.h>
#include <pxr/imaging/hd/tokens.h>

#include "Renderer.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_REGISTRY_FUNCTION(TfType) { HdRendererPluginRegistry::Define<HdWolfiPlugin>(); }

bool HdWolfiPlugin::IsSupported(const HdRendererCreateArgsSchema& schema,
                                std::string* reasonWhyNot) const {
  const auto gpu = schema.GetGpuEnabled();
  if (gpu && gpu->GetTypedValue(0.0f)) return true;
  if (reasonWhyNot) *reasonWhyNot = "WOLFI requires GPU rendering";
  return false;
}

HdContainerDataSourceHandle HdWolfiPlugin::GetSceneIndexCreateArgs() const {
  static const HdRenderDelegateInfo rendererInfo = {
      .materialBindingPurpose = TfToken(),
      // MaterialX networks (outputs:mtlx:surface), else the universal one.
      .materialRenderContexts = {TfToken("mtlx")},
      .renderSettingsNamespaces = {HdWolfiRenderSettingsTokens->wolfi},
      .isPrimvarFilteringNeeded = false,
      .shaderSourceTypes = {TfToken("mtlx")},
      .isCoordSysSupported = false,
  };

  static const HdContainerDataSourceHandle result =
      HdSceneIndexCreateArgsSchema::Builder()
          .SetMotionBlurSupport(HdRetainedTypedSampledDataSource<bool>::New(false))
          .SetCameraMotionBlurSupport(HdRetainedTypedSampledDataSource<bool>::New(false))
          .SetLegacyRenderDelegateInfo(
              HdRetainedTypedSampledDataSource<HdRenderDelegateInfo>::New(rendererInfo))
          .Build();
  return result;
}

std::unique_ptr<HdRenderer> HdWolfiPlugin::_CreateRenderer(
    HdSceneIndexBaseRefPtr const& sceneIndex,
    const HdRendererCreateArgsSchema& rendererCreateArgs) {
  return std::make_unique<HdWolfiRenderer>(sceneIndex, rendererCreateArgs.GetContainer());
}

HdRenderDelegate* HdWolfiPlugin::CreateRenderDelegate() { return nullptr; }

void HdWolfiPlugin::DeleteRenderDelegate(HdRenderDelegate*) {}

PXR_NAMESPACE_CLOSE_SCOPE
