#include "PrimFactory.h"

#include "Mesh.h"
#include "Prims.h"
#include "RenderSettings.h"
#include "SurfacePrims.h"

PXR_NAMESPACE_OPEN_SCOPE

HdWolfiPrimFactory::HdWolfiPrimFactory(HdWolfiSession* const session)
    : _session(session) {}

HdsiPrimManagingSceneIndexObserver::PrimBaseHandle HdWolfiPrimFactory::CreatePrim(
    const HdSceneIndexObserver::AddedPrimEntry& entry,
    const HdsiPrimManagingSceneIndexObserver* observer) {
  const HdContainerDataSourceHandle source =
      observer->GetSceneIndex()->GetPrim(entry.primPath).dataSource;

  if (entry.primType == HdPrimTypeTokens->geomSubset) {
    return std::make_shared<HdWolfiGeomSubset>(source, entry.primPath, observer,
                                               _session);
  }
  if (entry.primType == HdPrimTypeTokens->material) {
    return std::make_shared<HdWolfiMaterial>(source, entry.primPath, observer, _session);
  }
  if (entry.primType == HdPrimTypeTokens->distantLight ||
      entry.primType == HdPrimTypeTokens->sphereLight ||
      entry.primType == HdPrimTypeTokens->rectLight ||
      entry.primType == HdPrimTypeTokens->diskLight ||
      entry.primType == HdPrimTypeTokens->domeLight) {
    return std::make_shared<HdWolfiLight>(source, entry.primPath, entry.primType,
                                          observer, _session);
  }
  if (entry.primType == HdPrimTypeTokens->mesh) {
    return std::make_shared<HdWolfiMesh>(source, entry.primPath, observer, _session);
  }
  if (entry.primType == HdPrimTypeTokens->renderSettings) {
    return std::make_shared<HdWolfiRenderSettings>(source, entry.primPath, observer,
                                                   _session);
  }
  if (entry.primType == HdPrimTypeTokens->camera) {
    return std::make_shared<HdWolfiCamera>(source, entry.primPath, observer, _session);
  }
  if (entry.primType == HdPrimTypeTokens->instancer) {
    return std::make_shared<HdWolfiInstancer>(source, entry.primPath, observer, _session);
  }
  if (entry.primType == HdPrimTypeTokens->basisCurves) {
    return std::make_shared<HdWolfiBasisCurves>(source, entry.primPath, observer,
                                                _session);
  }

  return nullptr;
}

namespace {
class _WolfiPrimTypePriorityFunctor final
    : public HdsiPrimTypeNoticeBatchingSceneIndex::PrimTypePriorityFunctor {
 public:
  size_t GetPriorityForPrimType(const TfToken& primType) const override {
    if (primType == HdPrimTypeTokens->renderSettings) {
      return 0;
    }
    if (primType == HdPrimTypeTokens->camera) {
      return 1;
    }
    if (primType == HdPrimTypeTokens->material) return 2;
    if (primType == HdPrimTypeTokens->mesh || primType == HdPrimTypeTokens->basisCurves) {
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

HdContainerDataSourceHandle
HdWolfiPrimFactory::GetPrimTypeNoticeBatchingSceneIndexCreateArgs() {
  using FunctorHandle =
      HdsiPrimTypeNoticeBatchingSceneIndex::PrimTypePriorityFunctorHandle;

  static const HdContainerDataSourceHandle result = HdRetainedContainerDataSource::New(
      HdsiPrimTypeNoticeBatchingSceneIndexTokens->primTypePriorityFunctor,
      HdRetainedTypedSampledDataSource<FunctorHandle>::New(
          std::make_shared<_WolfiPrimTypePriorityFunctor>()));
  return result;
}

PXR_NAMESPACE_CLOSE_SCOPE
