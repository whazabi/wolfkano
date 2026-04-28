#include "Prims.h"

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/matrix4f.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/imaging/hd/instancerTopologySchema.h>
#include <pxr/imaging/hd/materialNodeSchema.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>

PXR_NAMESPACE_OPEN_SCOPE

namespace {

glm::mat4 _ToGlm(const GfMatrix4d& matrix) {
  glm::mat4 result(1.0f);
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 4; ++col) {
      result[row][col] = static_cast<float>(matrix[row][col]);
    }
  }
  return result;
}

glm::mat4 _ToGlm(const GfMatrix4f& matrix) {
  glm::mat4 result(1.0f);
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 4; ++col) {
      result[row][col] = matrix[row][col];
    }
  }
  return result;
}

glm::vec3 _ToVec3(const GfVec3f& value) { return {value[0], value[1], value[2]}; }

glm::vec3 _ToVec3(const GfVec3d& value) {
  return {static_cast<float>(value[0]), static_cast<float>(value[1]),
          static_cast<float>(value[2])};
}

template <typename T>
T _GetValue(const std::shared_ptr<HdTypedSampledDataSource<T>>& source, const T& fallback) {
  return source ? source->GetTypedValue(0.0f) : fallback;
}

template <typename T>
T _GetSampledValue(const HdSampledDataSourceHandle& source, const T& fallback) {
  if (const auto typed = std::dynamic_pointer_cast<HdTypedSampledDataSource<T>>(source)) {
    return typed->GetTypedValue(0.0f);
  }
  return fallback;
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

template <typename T>
T _GetPrimvarValue(const HdPrimvarsSchema& primvarsSchema, const TfToken& name,
                   const T& fallback) {
  const HdPrimvarSchema primvar = primvarsSchema.GetPrimvar(name);
  return _GetSampledValue(primvar.GetPrimvarValue(), fallback);
}

size_t _MaxInstanceCount(const VtVec3fArray& translations3f,
                         const VtVec3dArray& translations3d,
                         const VtVec3fArray& scales3f,
                         const VtVec3dArray& scales3d,
                         const VtArray<GfMatrix4d>& transforms4d,
                         const VtArray<GfMatrix4f>& transforms4f) {
  return std::max({translations3f.size(), translations3d.size(), scales3f.size(),
                   scales3d.size(), transforms4d.size(), transforms4f.size(),
                   static_cast<size_t>(1)});
}

glm::mat4 _GetInstanceTransform(size_t index, const VtVec3fArray& translations3f,
                                const VtVec3dArray& translations3d,
                                const VtVec3fArray& scales3f,
                                const VtVec3dArray& scales3d,
                                const VtArray<GfMatrix4d>& transforms4d,
                                const VtArray<GfMatrix4f>& transforms4f) {
  glm::mat4 result(1.0f);

  if (index < translations3f.size()) {
    result = result * glm::translate(glm::mat4(1.0f), _ToVec3(translations3f[index]));
  } else if (index < translations3d.size()) {
    result = result * glm::translate(glm::mat4(1.0f), _ToVec3(translations3d[index]));
  }

  if (index < scales3f.size()) {
    result = result * glm::scale(glm::mat4(1.0f), _ToVec3(scales3f[index]));
  } else if (index < scales3d.size()) {
    result = result * glm::scale(glm::mat4(1.0f), _ToVec3(scales3d[index]));
  }

  if (index < transforms4d.size()) {
    result = result * _ToGlm(transforms4d[index]);
  } else if (index < transforms4f.size()) {
    result = result * _ToGlm(transforms4f[index]);
  }

  return result;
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

HdWolfiInstancer::HdWolfiInstancer(HdContainerDataSourceHandle source,
                                   const SdfPath& primPath,
                                   const HdsiPrimManagingSceneIndexObserver* observer,
                                   HdWolfiSession* renderParam)
    : HdWolfiPrimBase(std::move(source), primPath, renderParam) {
  _Sync(observer);
}

HdWolfiInstancer::~HdWolfiInstancer() { _renderParam->RemoveInstancer(_primPath); }

void HdWolfiInstancer::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                              const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer);
}

void HdWolfiInstancer::_Sync(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);

  HdWolfiInstancerData instancerData;

  const HdXformSchema xformSchema = HdXformSchema::GetFromParent(_source);
  instancerData.transform = _ToGlm(_GetValue(xformSchema.GetMatrix(), GfMatrix4d(1.0)));

  const HdInstancerTopologySchema topologySchema =
      HdInstancerTopologySchema::GetFromParent(_source);
  const VtArray<SdfPath> prototypes =
      _GetValue(topologySchema.GetPrototypes(), VtArray<SdfPath>());
  instancerData.prototypes.reserve(prototypes.size());
  for (const SdfPath& prototype : prototypes) {
    instancerData.prototypes.push_back(prototype);
  }

  const HdIntArrayVectorSchema instanceIndices = topologySchema.GetInstanceIndices();
  instancerData.instanceIndices.reserve(instanceIndices.GetNumElements());
  for (size_t i = 0; i < instanceIndices.GetNumElements(); ++i) {
    const VtArray<int> indices = _GetValue(instanceIndices.GetElement(i), VtArray<int>());
    instancerData.instanceIndices.emplace_back(indices.begin(), indices.end());
  }

  instancerData.mask = _GetValue(topologySchema.GetMask(), VtArray<bool>());

  const HdPrimvarsSchema primvarsSchema = HdPrimvarsSchema::GetFromParent(_source);
  const VtVec3fArray translations3f =
      _GetPrimvarValue(primvarsSchema, HdInstancerTokens->instanceTranslations,
                       VtVec3fArray());
  const VtVec3dArray translations3d =
      translations3f.empty()
          ? _GetPrimvarValue(primvarsSchema, HdInstancerTokens->instanceTranslations,
                             VtVec3dArray())
          : VtVec3dArray();
  const VtVec3fArray scales3f =
      _GetPrimvarValue(primvarsSchema, HdInstancerTokens->instanceScales,
                       VtVec3fArray());
  const VtVec3dArray scales3d =
      scales3f.empty()
          ? _GetPrimvarValue(primvarsSchema, HdInstancerTokens->instanceScales,
                             VtVec3dArray())
          : VtVec3dArray();
  const VtArray<GfMatrix4d> transforms4d =
      _GetPrimvarValue(primvarsSchema, HdInstancerTokens->instanceTransforms,
                       VtArray<GfMatrix4d>());
  const VtArray<GfMatrix4f> transforms4f =
      transforms4d.empty()
          ? _GetPrimvarValue(primvarsSchema, HdInstancerTokens->instanceTransforms,
                             VtArray<GfMatrix4f>())
          : VtArray<GfMatrix4f>();

  const size_t instanceCount =
      _MaxInstanceCount(translations3f, translations3d, scales3f, scales3d,
                        transforms4d, transforms4f);
  instancerData.instanceTransforms.reserve(instanceCount);
  for (size_t i = 0; i < instanceCount; ++i) {
    instancerData.instanceTransforms.push_back(_GetInstanceTransform(
        i, translations3f, translations3d, scales3f, scales3d, transforms4d,
        transforms4f));
  }

  _renderParam->UpsertInstancer(_primPath, std::move(instancerData));
}

PXR_NAMESPACE_CLOSE_SCOPE
