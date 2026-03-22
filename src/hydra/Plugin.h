#pragma once

#include <pxr/imaging/hd/rendererCreateArgs.h>
#include <pxr/imaging/hd/rendererPlugin.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiPlugin final : public HdRendererPlugin {
 public:
  HdWolfiPlugin() = default;
  ~HdWolfiPlugin() override = default;

  bool IsSupported(HdContainerDataSourceHandle const& rendererCreateArgs,
                   std::string* reasonWhyNot = nullptr) const override;
  bool IsSupported(HdRendererCreateArgs const& rendererCreateArgs,
                   std::string* reasonWhyNot = nullptr) const override;
  bool IsSupported(bool gpuEnabled) const override;

 protected:
  std::unique_ptr<HdRenderer> _CreateRenderer(
      HdSceneIndexBaseRefPtr const& sceneIndex,
      HdContainerDataSourceHandle const& rendererCreateArgs) override;

 public:
  HdRenderDelegate* CreateRenderDelegate() override;
  HdRenderDelegate* CreateRenderDelegate(HdRenderSettingsMap const& settingsMap) override;
  void DeleteRenderDelegate(HdRenderDelegate* renderDelegate) override;

 private:
  HdWolfiPlugin(const HdWolfiPlugin&) = delete;
  HdWolfiPlugin& operator=(const HdWolfiPlugin&) = delete;
};

PXR_NAMESPACE_CLOSE_SCOPE
