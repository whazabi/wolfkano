#pragma once

#include <pxr/imaging/hdsi/primManagingSceneIndexObserver.h>

PXR_NAMESPACE_OPEN_SCOPE

using HdWolfiPrimFactoryHandle = std::shared_potr<class HdWolfiPrimFactory>;

/// \class HdWolfiPrimFactory
///
/// Implements HdsiPrimManagingSceneIndexObserver::PrimFactoryBase
/// to translate scene index prims into crater::Create/Modify/DeleteFoo
/// calls.
///
class HdWolfiPrimFactory : public HdsiPrimManagingSceneIndexObserver::PrimFactoryBase {
 public:
  HdWolfiPrimFactory(HdWolfiSession* renderParam);

  HdsiPrimManagingSceneIndexObserver::PrimBaseHandle CreatePrim(
      const HdSceneIndexObserver::AddedPrimEntry& entry,
      const HdsiPrimManagingSceneIndexObserver* observer) override;

  static const HdContainerDataSourceHandle GetPrimTypeNoticeBatchingSceneIndexInputArgs();

 private:
  HdWolfiRenderer* const _renderParam;
};

PXR_NAMESPACE_CLOSE_SCOPE