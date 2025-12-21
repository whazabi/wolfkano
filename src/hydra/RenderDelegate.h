#pragma once

#include "pxr/imaging/hd/renderDelegate.h"
#include "pxr/imaging/hd/resourceRegistry.h"
#include "pxr/imaging/hd/version.h"
#include "pxr/pxr.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiRenderDelegate : public HdRenderDelegate {
 public:
  HdWolfiRenderDelegate();
  HdWolfiRenderDelegate(HdRenderSettingsMap const& settingsMap);
  ~HdWolfiRenderDelegate() override;

  // ------------------------------------------------------------------------
  // Satisfying HdRenderDelegate
  // ------------------------------------------------------------------------
  HdRenderParam* GetRenderParam() const override;

  const TfTokenVector& GetSupportedRprimTypes() const override;
  const TfTokenVector& GetSupportedSprimTypes() const override;
  const TfTokenVector& GetSupportedBprimTypes() const override;

  HdResourceRegistrySharedPtr GetResourceRegistry() const override;

  /// Returns a list of user-configurable render settings.

  HdRenderSettingDescriptorList GetRenderSettingDescriptors() const override;

  VtDictionary GetRenderStats() const override;

  HdRenderPassSharedPtr CreateRenderPass(HdRenderIndex* index,
                                         HdRprimCollection const& collection) override;

  HdInstancer* CreateInstancer(HdSceneDelegate* delegate, SdfPath const& id) override;

  void DestroyInstancer(HdInstancer* instancer) override;

  HdRprim* CreateRprim(TfToken const& typeId, SdfPath const& rprimId) override;
  HdSprim* CreateSprim(TfToken const& typeId, SdfPath const& sprimId) override;
  HdBprim* CreateBprim(TfToken const& typeId, SdfPath const& bprimId) override;

  void DestroyRprim(HdRprim* rPrim) override;
  void DestroySprim(HdSprim* sPrim) override;
  void DestroyBprim(HdBprim* bPrim) override;

  HdSprim* CreateFallbackSprim(TfToken const& typeId) override;
  HdBprim* CreateFallbackBprim(TfToken const& typeId) override;

  HdAovDescriptor GetDefaultAovDescriptor(TfToken const& name) const override;

  void CommitResources(HdChangeTracker* tracker) override;

  TfToken GetMaterialBindingPurpose() const override;

  TfTokenVector GetMaterialRenderContexts() const override;

  TfTokenVector GetShaderSourceTypes() const override;

#if HD_API_VERSION > 46

  TfTokenVector GetRenderSettingsNamespaces() const override;
#endif

#if HD_API_VERSION >= 60

  HdContainerDataSourceHandle GetCapabilities() const override;
#endif

  void SetRenderSetting(TfToken const& key, VtValue const& value) override;

  bool IsPauseSupported() const override { return true; }
  /// Return true to indicate that stopping and restarting are supported.
  bool IsStopSupported() const override;
  /// Return true to indicate whether or not the rendering threads are active.
  bool IsStopped() const override;

  bool Pause() override;
  bool Resume() override;
  /// Stop background rendering threads.
  bool Stop(bool blocking) override;
  /// Restart background rendering threads.
  bool Restart() override;

#if HD_API_VERSION >= 55

  ////////////////////////////////////////////////////////////////////////////
  ///
  /// Hydra 2.0 API
  ///
  ////////////////////////////////////////////////////////////////////////////

  void SetTerminalSceneIndex(const HdSceneIndexBaseRefPtr& inputSceneIndex) override;

  void Update() override;

#if HD_API_VERSION >= 71

  bool IsParallelSyncEnabled(const TfToken& primType) const override;
#endif

#endif

  // ------------------------------------------------------------------------
  // Public (non-virtual) API
  // ------------------------------------------------------------------------

  HdRenderSettingsMap GetRenderSettingsMap() const;

  HdRenderIndex* GetRenderIndex() const;

 private:
  // This class does not support copying.
  HdWolfiRenderDelegate(const HdWolfiRenderDelegate&) = delete;
  HdWolfiRenderDelegate& operator=(const HdWolfiRenderDelegate&) = delete;

  void _Initialize();

  static int _GetCpuConfig(const HdRenderSettingsMap& settingsMap);

 protected:
  static const TfTokenVector SUPPORTED_RPRIM_TYPES;
  static const TfTokenVector SUPPORTED_SPRIM_TYPES;
  static const TfTokenVector SUPPORTED_BPRIM_TYPES;

  std::shared_ptr<HdWolfiSession> _renderParam;

  std::unique_ptr<HdWolfiSceneIndex> _antennaFactorySceneIndices;

  HdResourceRegistrySharedPtr _resourceRegistry;
  HdRenderPassSharedPtr _renderPass;
  HdRenderSettingDescriptorList _settingDescriptors;
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif  // EXT_RMANPKG_PLUGIN_RENDERMAN_PLUGIN_HD_PRMAN_RENDER_DELEGATE_H
