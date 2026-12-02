#pragma once

#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/rendererPlugin.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiPlugin final : public HdRendererPlugin {
 public:
  HdWolfiPlugin() = default;
  ~HdWolfiPlugin() override = default;

  bool IsSupported(const HdRendererCreateArgsSchema& rendererCreateArgs,
                   std::string* reasonWhyNot = nullptr) const override;

  HdContainerDataSourceHandle GetSceneIndexCreateArgs() const override;

 protected:
  std::unique_ptr<HdRenderer> _CreateRenderer(
      HdSceneIndexBaseRefPtr const& sceneIndex,
      const HdRendererCreateArgsSchema& rendererCreateArgs) override;

 public:
  // OpenUSD 26.08 keeps these Hydra 1.0 factories pure virtual even for
  // plugins that implement _CreateRenderer. They intentionally never create
  // a render delegate.
  HdRenderDelegate* CreateRenderDelegate() override;
  void DeleteRenderDelegate(HdRenderDelegate* renderDelegate) override;

 private:
  HdWolfiPlugin(const HdWolfiPlugin&) = delete;
  HdWolfiPlugin& operator=(const HdWolfiPlugin&) = delete;
};

PXR_NAMESPACE_CLOSE_SCOPE
