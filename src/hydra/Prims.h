#pragma once

#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/light.h>
#include <pxr/imaging/hd/lightSchema.h>
#include <pxr/imaging/hd/materialNetworkSchema.h>
#include <pxr/imaging/hd/materialSchema.h>
#include <pxr/imaging/hd/xformSchema.h>

#include "PrimBase.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiMaterial final : public HdWolfiPrimBase {
 public:
  HdWolfiMaterial(HdContainerDataSourceHandle source, const SdfPath& primPath,
                  const HdsiPrimManagingSceneIndexObserver* observer,
                  HdWolfiSession* renderParam);
  ~HdWolfiMaterial() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer);
};

class HdWolfiCamera final : public HdWolfiPrimBase {
 public:
  HdWolfiCamera(HdContainerDataSourceHandle source, const SdfPath& primPath,
                const HdsiPrimManagingSceneIndexObserver* observer,
                HdWolfiSession* renderParam);
  ~HdWolfiCamera() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer);
};

class HdWolfiLight final : public HdWolfiPrimBase {
 public:
  HdWolfiLight(HdContainerDataSourceHandle source, const SdfPath& primPath,
               const TfToken& primType, const HdsiPrimManagingSceneIndexObserver* observer,
               HdWolfiSession* renderParam);
  ~HdWolfiLight() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer);

  TfToken _primType;
};

class HdWolfiInstancer final : public HdWolfiPrimBase {
 public:
  HdWolfiInstancer(HdContainerDataSourceHandle source, const SdfPath& primPath,
                   const HdsiPrimManagingSceneIndexObserver* observer,
                   HdWolfiSession* renderParam);
  ~HdWolfiInstancer() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer);
};

PXR_NAMESPACE_CLOSE_SCOPE
