#pragma once

#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/resourceRegistry.h>
#include <pxr/imaging/hd/version.h>
#include <pxr/pxr.h>

PXR_NAMESPACE_OPEN_SCOPE

// -----------------------------------------------------------------------------
// Null Prims (The "Black Hole" optimization)
// -----------------------------------------------------------------------------
// In Hydra 2.0, we rely on Observers. However, the base class requires us to
// return objects. We return these "Null" objects that do absolutely nothing.
// This allows us to delete HdWolfiMesh.cpp, HdWolfiMaterial.cpp, etc.

class NullRprim : public HdRprim {
 public:
  NullRprim(SdfPath const& id) : HdRprim(id) {}
  void Sync(HdSceneDelegate*, HdRenderParam*, HdDirtyBits*, TfToken const&) override {}
  HdDirtyBits GetInitialDirtyBitsMask() const override { return 0; }
  HdDirtyBits _PropagateDirtyBits(HdDirtyBits bits) const override { return 0; }
  void _InitRepr(TfToken const&, HdDirtyBits) override {}
};

class NullSprim : public HdSprim {
 public:
  NullSprim(SdfPath const& id) : HdSprim(id) {}
  void Sync(HdSceneDelegate*, HdRenderParam*, HdDirtyBits*) override {}
  HdDirtyBits GetInitialDirtyBitsMask() const override { return 0; }
};

class NullBprim : public HdBprim {
 public:
  NullBprim(SdfPath const& id) : HdBprim(id) {}
  void Sync(HdSceneDelegate*, HdRenderParam*, HdDirtyBits*) override {}
  HdDirtyBits GetInitialDirtyBitsMask() const override { return 0; }
};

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

  TfTokenVector GetRenderSettingsNamespaces() const override;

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

  ////////////////////////////////////////////////////////////////////////////
  ///
  /// Hydra 2.0 API
  ///
  ////////////////////////////////////////////////////////////////////////////

  void SetTerminalSceneIndex(const HdSceneIndexBaseRefPtr& inputSceneIndex) override;

  void Update() override;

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

 protected:
  static const TfTokenVector SUPPORTED_RPRIM_TYPES;
  static const TfTokenVector SUPPORTED_SPRIM_TYPES;
  static const TfTokenVector SUPPORTED_BPRIM_TYPES;

  std::shared_ptr<HdWolfikanoRenderer> _renderParam;

  std::unique_ptr<HdWolfiSceneIndex> _wolfiSceneIndex;

  HdRenderPassSharedPtr _renderPass;
  HdRenderSettingDescriptorList _settingDescriptors;
};

PXR_NAMESPACE_CLOSE_SCOPE
