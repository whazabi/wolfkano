#include "Prims.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/imaging/hd/materialNodeSchema.h>

PXR_NAMESPACE_OPEN_SCOPE

namespace {

glm::mat4 _ToGlm(const GfMatrix4d& matrix) {
  glm::mat4 result(1.0f);
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 4; ++col) {
      result[col][row] = static_cast<float>(matrix[row][col]);
    }
  }
  return result;
}

template <typename T>
T _GetValue(const std::shared_ptr<HdTypedSampledDataSource<T>>& source, const T& fallback) {
  return source ? source->GetTypedValue(0.0f) : fallback;
}

template <typename T>
T _GetSampledValue(HdContainerDataSourceHandle container, const TfToken& name,
                   const T& fallback) {
  if (!container) {
    return fallback;
  }
  if (const auto typed =
          std::dynamic_pointer_cast<HdTypedSampledDataSource<T>>(container->Get(name))) {
    return typed->GetTypedValue(0.0f);
  }
  return fallback;
}

}  // namespace

HdWolfiMaterial::HdWolfiMaterial(HdContainerDataSourceHandle source, const SdfPath& primPath,
                                 const HdsiPrimManagingSceneIndexObserver* observer,
                                 HdWolfiSession* renderParam)
    : HdWolfiPrimBase(std::move(source), primPath, renderParam) {
  _Sync(observer);
}

HdWolfiMaterial::~HdWolfiMaterial() { _renderParam->RemoveMaterial(_primPath); }

void HdWolfiMaterial::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                             const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer);
}

void HdWolfiMaterial::_Sync(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);

  HdWolfiMaterialData materialData;
  const HdMaterialSchema materialSchema = HdMaterialSchema::GetFromParent(_source);
  materialData.renderContexts = materialSchema.GetRenderContexts();

  const TfTokenVector preferredContexts = {HdWolfiRenderSettingsTokens->wolfi,
                                           HdMaterialSchemaTokens->universalRenderContext};
  const HdMaterialNetworkSchema network = materialSchema.GetMaterialNetwork(preferredContexts);
  if (const HdContainerDataSourceHandle terminals = network.GetTerminals().GetContainer()) {
    const TfTokenVector terminalNames = terminals->GetNames();
    if (!terminalNames.empty()) {
      materialData.terminal = terminalNames.front();
    }
  }

  if (const HdContainerDataSourceHandle nodes = network.GetNodes().GetContainer()) {
    const TfTokenVector nodeNames = nodes->GetNames();
    if (!nodeNames.empty()) {
      const HdContainerDataSourceHandle nodeContainer =
          HdContainerDataSource::Cast(nodes->Get(nodeNames.front()));
      if (nodeContainer) {
        const HdMaterialNodeSchema nodeSchema(nodeContainer);
        materialData.surfaceNodeIdentifier =
            _GetValue(nodeSchema.GetNodeIdentifier(), TfToken()).GetString();
      }
    }
  }

  _renderParam->UpsertMaterial(_primPath, std::move(materialData));
}

HdWolfiCamera::HdWolfiCamera(HdContainerDataSourceHandle source, const SdfPath& primPath,
                             const HdsiPrimManagingSceneIndexObserver* observer,
                             HdWolfiSession* renderParam)
    : HdWolfiPrimBase(std::move(source), primPath, renderParam) {
  _Sync(observer);
}

HdWolfiCamera::~HdWolfiCamera() { _renderParam->RemoveCamera(_primPath); }

void HdWolfiCamera::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                           const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer);
}

void HdWolfiCamera::_Sync(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);

  HdWolfiCameraData cameraData;
  const HdXformSchema xformSchema = HdXformSchema::GetFromParent(_source);
  cameraData.transform = _ToGlm(_GetValue(xformSchema.GetMatrix(), GfMatrix4d(1.0)));

  const HdCameraSchema cameraSchema = HdCameraSchema::GetFromParent(_source);
  cameraData.projection =
      _GetValue(cameraSchema.GetProjection(), HdCameraSchemaTokens->perspective);
  cameraData.horizontalAperture =
      _GetValue(cameraSchema.GetHorizontalAperture(), cameraData.horizontalAperture);
  cameraData.verticalAperture =
      _GetValue(cameraSchema.GetVerticalAperture(), cameraData.verticalAperture);
  cameraData.focalLength = _GetValue(cameraSchema.GetFocalLength(), cameraData.focalLength);
  const GfVec2f clipRange =
      _GetValue(cameraSchema.GetClippingRange(), GfVec2f(0.1f, 1000000.0f));
  cameraData.clippingRange = glm::vec2(clipRange[0], clipRange[1]);

  _renderParam->UpsertCamera(_primPath, std::move(cameraData));
  _renderParam->SetActiveCamera(_primPath);
}

HdWolfiLight::HdWolfiLight(HdContainerDataSourceHandle source, const SdfPath& primPath,
                           const TfToken& primType,
                           const HdsiPrimManagingSceneIndexObserver* observer,
                           HdWolfiSession* renderParam)
    : HdWolfiPrimBase(std::move(source), primPath, renderParam), _primType(primType) {
  _Sync(observer);
}

HdWolfiLight::~HdWolfiLight() { _renderParam->RemoveLight(_primPath); }

void HdWolfiLight::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                          const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer);
}

void HdWolfiLight::_Sync(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);

  HdWolfiLightData lightData;
  lightData.type = _primType;

  const HdXformSchema xformSchema = HdXformSchema::GetFromParent(_source);
  lightData.transform = _ToGlm(_GetValue(xformSchema.GetMatrix(), GfMatrix4d(1.0)));

  const HdLightSchema lightSchema = HdLightSchema::GetFromParent(_source);
  const HdContainerDataSourceHandle lightContainer = lightSchema.GetContainer();
  const GfVec3f color = _GetSampledValue(lightContainer, HdLightTokens->color, GfVec3f(1.0f));
  lightData.color = glm::vec3(color[0], color[1], color[2]);
  lightData.intensity = _GetSampledValue(lightContainer, HdLightTokens->intensity, 1.0f);
  lightData.exposure = _GetSampledValue(lightContainer, HdLightTokens->exposure, 0.0f);
  lightData.diffuse = _GetSampledValue(lightContainer, HdLightTokens->diffuse, true);
  lightData.specular = _GetSampledValue(lightContainer, HdLightTokens->specular, true);

  _renderParam->UpsertLight(_primPath, std::move(lightData));
}

PXR_NAMESPACE_CLOSE_SCOPE
