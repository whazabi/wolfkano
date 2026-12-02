#pragma once
#include "PrimBase.h"
PXR_NAMESPACE_OPEN_SCOPE
class HdWolfiMaterial final : public HdWolfiPrimBase {
 public:
  HdWolfiMaterial(HdContainerDataSourceHandle, const SdfPath&,
                  const HdsiPrimManagingSceneIndexObserver*, HdWolfiSession*);
  ~HdWolfiMaterial() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
              const HdsiPrimManagingSceneIndexObserver*) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver*);
};
class HdWolfiGeomSubset final : public HdWolfiPrimBase {
 public:
  HdWolfiGeomSubset(HdContainerDataSourceHandle, const SdfPath&,
                    const HdsiPrimManagingSceneIndexObserver*, HdWolfiSession*);
  ~HdWolfiGeomSubset() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
              const HdsiPrimManagingSceneIndexObserver*) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver*);
};
class HdWolfiLight final : public HdWolfiPrimBase {
 public:
  HdWolfiLight(HdContainerDataSourceHandle, const SdfPath&, const TfToken&,
               const HdsiPrimManagingSceneIndexObserver*, HdWolfiSession*);
  ~HdWolfiLight() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
              const HdsiPrimManagingSceneIndexObserver*) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver*);
  TfToken _type;
};
PXR_NAMESPACE_CLOSE_SCOPE
