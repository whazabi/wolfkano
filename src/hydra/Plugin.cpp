#include "Plugin.h"

#include <pxr/imaging/hd/renderDelegateInfo.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/sceneIndexCreateArgsSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>

#include "Renderer.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_REGISTRY_FUNCTION(TfType) { HdRendererPluginRegistry::Define<HdWolfiPlugin>(); }

namespace {

bool _CheckSupport(bool gpuEnabled, Hgi* hgi, std::string* reasonWhyNot) {
  auto reject = [reasonWhyNot](const char* reason) {
    if (reasonWhyNot) {
      *reasonWhyNot = reason;
    }
    return false;
  };

  if (!gpuEnabled) {
    return reject("WOLFI requires GPU rendering");
  }
  if (!hgi) {
    return reject("WOLFI requires an application-owned Hgi driver");
  }
  if (hgi->GetAPIName() != HgiTokens->Vulkan) {
    return reject("WOLFI requires the Vulkan Hgi backend");
  }
  if (!hgi->IsBackendSupported()) {
    return reject("The Vulkan Hgi backend is not supported");
  }
  return true;
}

Hgi* _GetHgi(const HdRendererCreateArgsSchema& schema) {
  const HdSampledDataSourceHandle source =
      schema.GetDrivers().Get(HdRendererCreateArgsSchemaTokens->hgi);
  const auto typed = HdTypedSampledDataSource<Hgi*>::Cast(source);
  return typed ? typed->GetTypedValue(0.0f) : nullptr;
}

}  // namespace

bool HdWolfiPlugin::IsSupported(const HdRendererCreateArgsSchema& schema,
                                std::string* reasonWhyNot) const {
  const HdBoolDataSourceHandle gpuSource = schema.GetGpuEnabled();
  const bool gpuEnabled = gpuSource && gpuSource->GetTypedValue(0.0f);
  return _CheckSupport(gpuEnabled, _GetHgi(schema), reasonWhyNot);
}

HdContainerDataSourceHandle HdWolfiPlugin::GetSceneIndexCreateArgs() const {
  static const HdRenderDelegateInfo rendererInfo = {
      .materialBindingPurpose = TfToken(),
      .materialRenderContexts = {},
      .renderSettingsNamespaces = {HdWolfiRenderSettingsTokens->wolfi},
      .isPrimvarFilteringNeeded = false,
      .shaderSourceTypes = {},
      .isCoordSysSupported = false,
  };

  static const HdContainerDataSourceHandle result =
      HdSceneIndexCreateArgsSchema::Builder()
          .SetMotionBlurSupport(HdRetainedTypedSampledDataSource<bool>::New(false))
          .SetCameraMotionBlurSupport(
              HdRetainedTypedSampledDataSource<bool>::New(false))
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
