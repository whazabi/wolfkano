#include "Plugin.h"

#include <pxr/imaging/hd/rendererPluginRegistry.h>

#include "Renderer.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_REGISTRY_FUNCTION(TfType) { HdRendererPluginRegistry::Define<HdWolfiPlugin>(); }

bool HdWolfiPlugin::IsSupported(HdContainerDataSourceHandle const&, std::string*) const {
  return true;
}

bool HdWolfiPlugin::IsSupported(HdRendererCreateArgs const&, std::string*) const { return true; }

bool HdWolfiPlugin::IsSupported(bool gpuEnabled) const { return gpuEnabled; }

std::unique_ptr<HdRenderer> HdWolfiPlugin::_CreateRenderer(
    HdSceneIndexBaseRefPtr const& sceneIndex,
    HdContainerDataSourceHandle const& rendererCreateArgs) {
  return std::make_unique<HdWolfiRenderer>(sceneIndex, rendererCreateArgs);
}

HdRenderDelegate* HdWolfiPlugin::CreateRenderDelegate() { return nullptr; }

HdRenderDelegate* HdWolfiPlugin::CreateRenderDelegate(HdRenderSettingsMap const&) {
  return nullptr;
}

void HdWolfiPlugin::DeleteRenderDelegate(HdRenderDelegate*) {}

PXR_NAMESPACE_CLOSE_SCOPE
