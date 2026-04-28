#include "PrimFactory.h"

#include "Mesh.h"
#include "Prims.h"
#include "RenderSettings.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiPrimFactory::HdWolfiPrimFactory(HdWolfiSession* const renderParam)
    : _renderParam(renderParam) {}

HdsiPrimManagingSceneIndexObserver::PrimBaseHandle HdWolfiPrimFactory::CreatePrim(
    const HdSceneIndexObserver::AddedPrimEntry& entry,
    const HdsiPrimManagingSceneIndexObserver* observer) {
  const HdContainerDataSourceHandle source =
      observer->GetSceneIndex()->GetPrim(entry.primPath).dataSource;

  if (entry.primType == HdPrimTypeTokens->mesh) {
    return std::make_shared<HdWolfiMesh>(source, entry.primPath, observer, _renderParam);
  }
  if (entry.primType == HdPrimTypeTokens->material) {
    return std::make_shared<HdWolfiMaterial>(source, entry.primPath, observer, _renderParam);
  }
  if (entry.primType == HdPrimTypeTokens->renderSettings) {
    return std::make_shared<HdWolfiRenderSettings>(source, entry.primPath, observer,
                                                   _renderParam);
  }
  if (entry.primType == HdPrimTypeTokens->camera) {
    return std::make_shared<HdWolfiCamera>(source, entry.primPath, observer, _renderParam);
  }
  if (entry.primType == HdPrimTypeTokens->instancer) {
    return std::make_shared<HdWolfiInstancer>(source, entry.primPath, observer,
                                              _renderParam);
  }
  if (entry.primType == HdPrimTypeTokens->light ||
      entry.primType == HdPrimTypeTokens->sphereLight ||
      entry.primType == HdPrimTypeTokens->distantLight ||
      entry.primType == HdPrimTypeTokens->rectLight ||
      entry.primType == HdPrimTypeTokens->diskLight ||
      entry.primType == HdPrimTypeTokens->domeLight ||
      entry.primType == HdPrimTypeTokens->cylinderLight) {
    return std::make_shared<HdWolfiLight>(source, entry.primPath, entry.primType, observer,
                                          _renderParam);
  }

  return nullptr;
}

namespace {
class _WolfiPrimTypePriorityFunctor final
    : public HdsiPrimTypeNoticeBatchingSceneIndex::PrimTypePriorityFunctor {
 public:
  size_t GetPriorityForPrimType(const TfToken& primType) const override {
    if (primType == HdPrimTypeTokens->material ||
        primType == HdPrimTypeTokens->renderSettings) {
      return 0;
    }
    if (primType == HdPrimTypeTokens->camera) {
      return 1;
    }
    if (primType == HdPrimTypeTokens->light || primType == HdPrimTypeTokens->sphereLight ||
        primType == HdPrimTypeTokens->distantLight || primType == HdPrimTypeTokens->rectLight ||
        primType == HdPrimTypeTokens->diskLight || primType == HdPrimTypeTokens->domeLight ||
        primType == HdPrimTypeTokens->cylinderLight) {
      return 2;
    }
    if (primType == HdPrimTypeTokens->mesh) {
      return 3;
    }
    if (primType == HdPrimTypeTokens->instancer) {
      return 3;
    }
    return 4;
  }

  size_t GetNumPriorities() const override { return 5; }
};
}  // namespace

HdContainerDataSourceHandle HdWolfiPrimFactory::GetPrimTypeNoticeBatchingSceneIndexInputArgs() {
  using FunctorHandle =
      HdsiPrimTypeNoticeBatchingSceneIndex::PrimTypePriorityFunctorHandle;

  static const HdContainerDataSourceHandle result = HdRetainedContainerDataSource::New(
      HdsiPrimTypeNoticeBatchingSceneIndexTokens->primTypePriorityFunctor,
      HdRetainedTypedSampledDataSource<FunctorHandle>::New(
          std::make_shared<_WolfiPrimTypePriorityFunctor>()));
  return result;
}

PXR_NAMESPACE_CLOSE_SCOPE
