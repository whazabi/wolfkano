#pragma once

#include <pxr/imaging/hd/rendererPlugin.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiPlugin : public HdRendererPlugin {
 public:
  HdWolfiPlugin() = default;
  ~HdWolfiPlugin() override = default;

  /* Hydra 2.0 */
  bool IsSupported(HdContainerDataSourceHandle const& rendererCreateArgs,
                   std::string* reasonWhyNot = nullptr) const override;
  
  

  /* Hydra 1.0 */
  bool IsSupported(bool gpuEnabled) const override;

  HdRenderDelegate* CreateRenderDelegate() override;
  HdRenderDelegate* CreateRenderDelegate(HdRenderSettingsMap const& settingsMap) override;

  void DeleteRenderDelegate(HdRenderDelegate* renderDelegate) override;

 private:
  HdWolfiPlugin(const HdWolfiPlugin&) = delete;
  HdWolfiPlugin& operator=(const HdWolfiPlugin&) = delete;
};

PXR_NAMESPACE_CLOSE_SCOPE
