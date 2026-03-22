#include "Plugin.h"

#include <pxr/imaging/hd/rendererPluginRegistry.h>

#include "RenderDelegate.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_REGISTRY_FUNCTION(TfType) { HdRendererPlugin::Define<HdWolfiPlugin>(); }

bool HdWolfiPlugin::IsSupported(HdRendererCreateArgs const& rendererCreateArgs,
                                std::string* reason) const {
  const bool gpuEnabled = rendererCreateArgs.gpuEnabled;
  const bool support =
      gpuEnabled && HdWolfiRenderDelegate::IsSupported(rendererCreateArgs);
  if (!support) {
    TF_DEBUG(HD_RENDERER_PLUGIN)
        .Msg("HdWolfiPlugin: Not supported on this system: %s\n",
             gpuEnabled ? "Graphics interface not supported" : "GPU disabled");
    if (reason) {
      *reason = gpuEnabled ? "Graphics interface not supported" : "GPU disabled";
    }
  }
  return support;
}

HdRenderDelegate* HdWolfiPlugin::CreateRenderDelegate() {
  return new HdWolfiRenderDelegate();
}

HdRenderDelegate* HdWolfiPlugin::CreateRenderDelegate(
    HdRenderSettingsMap const& settingsMap) {
  return new HdWolfiRenderDelegate(settingsMap);
}

void HdWolfiPlugin::DeleteRenderDelegate(HdRenderDelegate* renderDelegate) {
  delete renderDelegate;
}

PXR_NAMESPACE_CLOSE_SCOPE