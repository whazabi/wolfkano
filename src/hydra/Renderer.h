#pragma once

#include <cstdint>
#include <map>
#include <memory>

#include <pxr/base/gf/matrix4d.h>
#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/legacyRenderControlInterface.h>
#include <pxr/imaging/hd/renderer.h>

#include "SceneIndex.h"
#include "Session.h"

namespace whzcore {
class Buffer;
class CommandQueueManager;
class Context;
class FrameBuffer;
class Pipeline;
class RenderPass;
class ShaderModule;
class Texture;
}  // namespace whzcore

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiRenderBuffer;

class HD_WOLFI_API HdWolfiRenderer final : public HdRenderer {
 public:
  HdWolfiRenderer(const HdSceneIndexBaseRefPtr& sceneIndex,
                  HdContainerDataSourceHandle const& rendererCreateArgs);
  ~HdWolfiRenderer() override;

  static const SdfPath& GetColorAovPath();

  HdLegacyRenderControlInterface* GetLegacyRenderControl() override;

  void UpdateScene();

  HdRenderSettingDescriptorList GetRenderSettingDescriptors() const;
  VtValue GetRenderSetting(const TfToken& key) const;
  void SetRenderSetting(const TfToken& key, VtValue const& value);

  TfToken GetMaterialBindingPurpose() const;
  TfTokenVector GetMaterialRenderContexts() const;
  TfTokenVector GetRenderSettingsNamespaces() const;

  VtDictionary GetRenderStats() const;

  bool IsPauseSupported() const;
  bool Pause();
  bool Resume();
  bool IsStopSupported() const;
  bool Stop(bool blocking);
  bool Restart();

 private:
  class LegacyRenderControl final : public HdLegacyRenderControlInterface {
   public:
    explicit LegacyRenderControl(HdWolfiRenderer* renderer);

    void Execute(const SdfPathVector& taskPaths) override;
    bool AreTasksConverged(const SdfPathVector& taskPaths) const override;
    bool GetTaskContextData(const TfToken& name, VtValue* data) const override;
    void SetTaskContextData(const TfToken& name, const VtValue& data) override;

    HdAovDescriptor GetDefaultAovDescriptor(const TfToken& name) const override;
    HdRenderBuffer* GetRenderBuffer(const SdfPath& path) const override;

    HdRenderSettingDescriptorList GetRenderSettingDescriptors() const override;
    VtValue GetRenderSetting(const TfToken& name) const override;
    void SetRenderSetting(const TfToken& name, VtValue const& value) override;

    HdCommandDescriptors GetCommandDescriptors() override;
    bool InvokeCommand(TfToken const& name, const HdCommandArgs& args) override;

    bool IsPauseSupported() const override;
    bool Pause() override;
    bool Resume() override;
    bool IsStopSupported() const override;
    bool Stop(bool blocking) override;
    bool Restart() override;

    TfToken GetMaterialBindingPurpose() const override;
    TfTokenVector GetMaterialRenderContexts() const override;
    TfTokenVector GetRenderSettingsNamespaces() const override;
    bool IsPrimvarFilteringNeeded() const override;
    TfTokenVector GetShaderSourceTypes() const override;
    bool IsCoordSysSupported() const override;
    bool RequiresStormTasks() const override;
    VtDictionary GetRenderStats() override;
    SdfPath GetRprimPathFromPrimId(int primIdx) override;

   private:
    HdWolfiRenderer* const _renderer;
    VtDictionary _taskContext;
  };

  void _InitializeSettings();
  void _EnsureOffscreenResources(uint32_t width, uint32_t height);
  void _ConfigureRenderBuffers(const HdRenderPassAovBindingVector& aovBindings,
                               uint32_t width, uint32_t height);
  void _RenderSnapshot(const HdWolfiSceneSnapshot& snapshot,
                       const GfMatrix4d* viewProjectionOverride = nullptr);
  HdAovDescriptor _GetDefaultAovDescriptor(const TfToken& name) const;
  HdWolfiRenderBuffer* _GetColorRenderBuffer() const;
  HdWolfiRenderBuffer* _GetDepthRenderBuffer() const;

  HdContainerDataSourceHandle _rendererCreateArgs;
  std::shared_ptr<HdWolfiSession> _session;
  std::unique_ptr<HdWolfiSceneIndex> _sceneIndexObserver;
  HdRenderSettingsMap _settingsMap;
  HdRenderSettingDescriptorList _settingDescriptors;
  std::map<SdfPath, std::unique_ptr<HdWolfiRenderBuffer>> _renderBuffers;
  SdfPath _colorRenderBufferPath;
  SdfPath _depthRenderBufferPath;
  uint32_t _renderWidth = 0;
  uint32_t _renderHeight = 0;
  std::unique_ptr<whzcore::Context> _context;
  std::unique_ptr<whzcore::CommandQueueManager> _graphicsQueue;
  std::shared_ptr<whzcore::Texture> _colorTexture;
  std::shared_ptr<whzcore::Texture> _depthTexture;
  std::shared_ptr<whzcore::Buffer> _readbackBuffer;
  std::shared_ptr<whzcore::Buffer> _depthReadbackBuffer;
  std::shared_ptr<whzcore::RenderPass> _renderPass;
  std::unique_ptr<whzcore::FrameBuffer> _frameBuffer;
  std::shared_ptr<whzcore::ShaderModule> _vertexShader;
  std::shared_ptr<whzcore::ShaderModule> _fragmentShader;
  std::shared_ptr<whzcore::Pipeline> _pipeline;
  LegacyRenderControl _legacyRenderControl;
};

PXR_NAMESPACE_CLOSE_SCOPE
