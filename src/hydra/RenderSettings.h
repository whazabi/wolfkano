#pragma once

#include <pxr/imaging/hd/renderSettingsSchema.h>

#include "PrimBase.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdWolfiRenderSettings final : public HdWolfiPrimBase {
 public:
  HdWolfiRenderSettings(HdContainerDataSourceHandle source, const SdfPath& primPath,
                        const HdsiPrimManagingSceneIndexObserver* observer,
                        HdWolfiSession* renderParam);
  ~HdWolfiRenderSettings() override;

 protected:
  void _Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
              const HdsiPrimManagingSceneIndexObserver* observer) override;

 private:
  void _Sync(const HdsiPrimManagingSceneIndexObserver* observer);
};

PXR_NAMESPACE_CLOSE_SCOPE
