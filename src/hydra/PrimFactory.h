#pragma once

#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdsi/primManagingSceneIndexObserver.h>
#include <pxr/imaging/hdsi/primTypeNoticeBatchingSceneIndex.h>

#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiPrimFactory final
    : public HdsiPrimManagingSceneIndexObserver::PrimFactoryBase {
 public:
  explicit HdWolfiPrimFactory(HdWolfiSession* renderParam);

  HdsiPrimManagingSceneIndexObserver::PrimBaseHandle CreatePrim(
      const HdSceneIndexObserver::AddedPrimEntry& entry,
      const HdsiPrimManagingSceneIndexObserver* observer) override;

  static HdContainerDataSourceHandle GetPrimTypeNoticeBatchingSceneIndexInputArgs();

 private:
  HdWolfiSession* const _renderParam;
};

PXR_NAMESPACE_CLOSE_SCOPE
