#pragma once

#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/legacyRenderControlInterface.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/renderer.h>
#include <pxr/imaging/hgi/buffer.h>
#include <pxr/imaging/hgi/graphicsPipeline.h>
#include <pxr/imaging/hgi/shaderFunction.h>
#include <pxr/imaging/hgi/shaderProgram.h>

#include <pxr/imaging/hgiInterop/hgiInterop.h>

#include <set>
#include <map>
#include <memory>
#include <optional>

#include "SceneIndex.h"
#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

class Hgi;
class HdWolfiRenderBuffer;
class HdWolfiSurfaceRenderer;
struct HdxRenderTaskParams;
class HdRprimCollection;

class HD_WOLFI_API HdWolfiRenderer final : public HdRenderer {
 public:
  HdWolfiRenderer(const HdSceneIndexBaseRefPtr& sceneIndex,
                  const HdContainerDataSourceHandle& rendererCreateArgs);
  ~HdWolfiRenderer() override;

  HdLegacyRenderControlInterface* GetLegacyRenderControl() override;

 private:
  struct GpuPrimitive {
    HgiBufferHandle vertices;
    HgiBufferHandle indices;
    uint32_t indexCount = 0;
    uint32_t vertexCount = 0;
  };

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
    void SetRenderSetting(const TfToken& name, const VtValue& value) override;
    HdCommandDescriptors GetCommandDescriptors() override;
    bool InvokeCommand(const TfToken& name, const HdCommandArgs& args) override;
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
    friend class HdWolfiRenderer;
  };

  void _Execute(const SdfPathVector& taskPaths);
  void _Render(const HdxRenderTaskParams& params,
               const HdRprimCollection& collection,
               const TfTokenVector& renderTags);
  void _Pick();
  HdAovDescriptor _GetDefaultAovDescriptor(const TfToken& name) const;
  HdWolfiRenderBuffer* _GetRenderBuffer(const SdfPath& path) const;
  void _ConfigureRenderBuffers(const HdRenderPassAovBindingVector& bindings,
                               const HdxRenderTaskParams& params,
                               const std::optional<HdWolfiRenderSettingsData>&
                                   renderSettings);
  bool _CreatePipelines();
  void _DestroyPipelines();
  void _SyncGeometry(const HdWolfiSceneSnapshot& snapshot);
  void _DestroyGeometry();

  HdSceneIndexBaseRefPtr _terminalSceneIndex;
  Hgi* _hgi = nullptr;  // application-owned; must outlive this renderer
  std::shared_ptr<HdWolfiSession> _session;
  std::unique_ptr<HdWolfiSceneIndex> _sceneIndexObserver;
  std::map<SdfPath, std::unique_ptr<HdWolfiRenderBuffer>> _renderBuffers;
  std::map<SdfPath, GpuPrimitive> _gpuMeshes;
  std::map<SdfPath, GpuPrimitive> _gpuCurves;
  HgiShaderFunctionHandle _vertexShader;
  HgiShaderFunctionHandle _fragmentShader;
  HgiShaderFunctionHandle _idFragmentShader;
  HgiShaderProgramHandle _shaderProgram;
  HgiShaderProgramHandle _idShaderProgram;
  HgiGraphicsPipelineHandle _meshPipeline;
  HgiGraphicsPipelineHandle _curvePipeline;
  HgiGraphicsPipelineHandle _idPipeline;
  HdRenderSettingsMap _settings;
  uint64_t _gpuSceneVersion = ~uint64_t(0);
  std::unique_ptr<HdWolfiSurfaceRenderer> _surface;
  HgiInterop _interop;
  std::set<std::string> _unsupportedTasks;
  LegacyRenderControl _legacyRenderControl;
};

PXR_NAMESPACE_CLOSE_SCOPE
