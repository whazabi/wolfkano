#pragma once

#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/legacyRenderControlInterface.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/renderer.h>
#include <pxr/imaging/hgiInterop/hgiInterop.h>

#include <map>
#include <memory>
#include <optional>
#include <set>

#include "SceneIndex.h"
#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

class Hgi;
class HdWolfiRenderBuffer;
class HdWolfiEngineAdapter;
class HdWolfiGLContext;
struct HdxRenderTaskParams;
class HdRprimCollection;

class HD_WOLFI_API HdWolfiRenderer final : public HdRenderer {
 public:
  HdWolfiRenderer(const HdSceneIndexBaseRefPtr& sceneIndex,
                  const HdContainerDataSourceHandle& rendererCreateArgs);
  ~HdWolfiRenderer() override;

  HdLegacyRenderControlInterface* GetLegacyRenderControl() override;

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
  void _ResetGLResources();
  void _Render(const HdxRenderTaskParams& params, const HdRprimCollection& collection,
               const TfTokenVector& renderTags);
  void _Pick();
  HdAovDescriptor _GetDefaultAovDescriptor(const TfToken& name) const;
  HdWolfiRenderBuffer* _GetRenderBuffer(const SdfPath& path) const;
  void _ConfigureRenderBuffers(
      const HdRenderPassAovBindingVector& bindings, const HdxRenderTaskParams& params,
      const std::optional<HdWolfiRenderSettingsData>& renderSettings);

  HdSceneIndexBaseRefPtr _terminalSceneIndex;
  Hgi* _hgi = nullptr;  // application-owned; must outlive this renderer
  std::shared_ptr<HdWolfiSession> _session;
  std::unique_ptr<HdWolfiSceneIndex> _sceneIndexObserver;
  std::map<SdfPath, std::unique_ptr<HdWolfiRenderBuffer>> _renderBuffers;
  HdRenderSettingsMap _settings;
  // Scene index notice processing and queued prim syncs of the last Execute.
  double _sceneUpdateMs = 0, _snapshotMs = 0, _resourceSyncMs = 0, _drawMs = 0;
  std::unique_ptr<HdWolfiEngineAdapter> _engine;
  std::shared_ptr<HdWolfiGLContext> _glContext;
  std::unique_ptr<Hgi> _ownedPresentationHgi;
  std::unique_ptr<HgiInterop> _interop;
  std::string _presentationMode = "none";
  VtDictionary _presentationOutputs;
  int64_t _presentationCopies = 0, _presentationStaging = 0;
  int64_t _presentationFailures = 0;
  bool _renderConverged = true;
  std::map<std::string, SdfPath> _outputPaths;
  std::set<std::string> _unsupportedTasks;
  // Host color correction requested by an HdxColorCorrectionTask.
  bool _encodeSRGB = false;
  LegacyRenderControl _legacyRenderControl;
};

PXR_NAMESPACE_CLOSE_SCOPE
