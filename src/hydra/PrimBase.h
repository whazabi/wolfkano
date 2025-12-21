#pragma once

#include <pxr/imaging/hdsi/primManagingSceneIndexObserver.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiPrimBase : public HdsiPrimManagingSceneIndexObserver::PrimBase {
 public:
  HdWolfiPrimBase(HdWolfiPrimBase* renderParam) : _renderParam(renderParam) {};
  ~HdWolfiPrimBase() override = default;

  HdWolfiRenderer* _renderParam;
};

PXR_NAMESPACE_CLOSE_SCOPE