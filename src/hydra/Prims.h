#pragma once

#include <pxr/imaging/hd/basisCurvesSchema.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/xformSchema.h>

#include "PrimBase.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiCamera final : public HdWolfiPrimBase {
 public:
  HdWolfiCamera(HdContainerDataSourceHandle source, const SdfPath& primPath,
                const HdsiPrimManagingSceneIndexObserver* observer,
                HdWolfiSession* session);
  ~HdWolfiCamera() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer);
};

class HdWolfiInstancer final : public HdWolfiPrimBase {
 public:
  HdWolfiInstancer(HdContainerDataSourceHandle source, const SdfPath& primPath,
                   const HdsiPrimManagingSceneIndexObserver* observer,
                   HdWolfiSession* session);
  ~HdWolfiInstancer() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer);
};

class HdWolfiBasisCurves final : public HdWolfiPrimBase {
 public:
  HdWolfiBasisCurves(HdContainerDataSourceHandle source, const SdfPath& primPath,
                     const HdsiPrimManagingSceneIndexObserver* observer,
                     HdWolfiSession* session);
  ~HdWolfiBasisCurves() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer,
             bool geometryDirty = true);
  HdWolfiCurveData _data;
};

PXR_NAMESPACE_CLOSE_SCOPE
