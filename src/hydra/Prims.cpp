#include "Prims.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/matrix4f.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/vt/array.h>
#include <pxr/imaging/hd/basisCurvesTopologySchema.h>
#include <pxr/imaging/hd/instancerTopologySchema.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/purposeSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/visibilitySchema.h>

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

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
T _GetValue(const std::shared_ptr<HdTypedSampledDataSource<T>>& source,
            const T& fallback) {
  return source ? source->GetTypedValue(0.0f) : fallback;
}

template <typename T>
T _GetSampled(const HdSampledDataSourceHandle& source, const T& fallback) {
  if (const auto typed = HdTypedSampledDataSource<T>::Cast(source)) {
    return typed->GetTypedValue(0.0f);
  }
  return fallback;
}

template <typename T>
T _GetPrimvar(const HdPrimvarsSchema& primvars, const TfToken& name, const T& fallback) {
  return _GetSampled(primvars.GetPrimvar(name).GetPrimvarValue(), fallback);
}

}  // namespace

HdWolfiCamera::HdWolfiCamera(HdContainerDataSourceHandle source, const SdfPath& primPath,
                             const HdsiPrimManagingSceneIndexObserver* observer,
                             HdWolfiSession* session)
    : HdWolfiPrimBase(std::move(source), primPath, session) {
  _Sync(observer);
}

HdWolfiCamera::~HdWolfiCamera() { _session->RemoveCamera(_primPath, _registration); }

void HdWolfiCamera::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                           const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer);
}

void HdWolfiCamera::_Sync(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);
  HdWolfiCameraData data;
  data.transform = _ToGlm(
      _GetValue(HdXformSchema::GetFromParent(_source).GetMatrix(), GfMatrix4d(1.0)));
  const HdCameraSchema camera = HdCameraSchema::GetFromParent(_source);
  data.projection = _GetValue(camera.GetProjection(), HdCameraSchemaTokens->perspective);
  data.horizontalAperture =
      _GetValue(camera.GetHorizontalAperture(), data.horizontalAperture);
  data.verticalAperture = _GetValue(camera.GetVerticalAperture(), data.verticalAperture);
  data.focalLength = _GetValue(camera.GetFocalLength(), data.focalLength);
  const GfVec2f clipping =
      _GetValue(camera.GetClippingRange(), GfVec2f(0.1f, 1000000.0f));
  data.clippingRange = {clipping[0], clipping[1]};
  _registration = _session->UpsertCamera(_primPath, std::move(data));
}

HdWolfiInstancer::HdWolfiInstancer(HdContainerDataSourceHandle source,
                                   const SdfPath& primPath,
                                   const HdsiPrimManagingSceneIndexObserver* observer,
                                   HdWolfiSession* session)
    : HdWolfiPrimBase(std::move(source), primPath, session) {
  _Sync(observer);
}

HdWolfiInstancer::~HdWolfiInstancer() {
  _session->RemoveInstancer(_primPath, _registration);
}

void HdWolfiInstancer::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                              const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer);
}

void HdWolfiInstancer::_Sync(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);
  HdWolfiInstancerData data;
  data.transform = _ToGlm(
      _GetValue(HdXformSchema::GetFromParent(_source).GetMatrix(), GfMatrix4d(1.0)));

  const HdInstancerTopologySchema topology =
      HdInstancerTopologySchema::GetFromParent(_source);
  const VtArray<SdfPath> prototypes =
      _GetValue(topology.GetPrototypes(), VtArray<SdfPath>());
  data.prototypes.assign(prototypes.begin(), prototypes.end());
  const HdIntArrayVectorSchema instanceIndices = topology.GetInstanceIndices();
  for (size_t i = 0; i < instanceIndices.GetNumElements(); ++i) {
    const VtArray<int> values = _GetValue(instanceIndices.GetElement(i), VtArray<int>());
    data.instanceIndices.emplace_back(values.begin(), values.end());
  }
  data.mask = _GetValue(topology.GetMask(), VtArray<bool>());

  const HdPrimvarsSchema primvars = HdPrimvarsSchema::GetFromParent(_source);
  const VtVec3fArray translations =
      _GetPrimvar(primvars, HdInstancerTokens->instanceTranslations, VtVec3fArray());
  const VtVec3fArray scales =
      _GetPrimvar(primvars, HdInstancerTokens->instanceScales, VtVec3fArray());
  const VtVec4fArray rotations =
      _GetPrimvar(primvars, HdInstancerTokens->instanceRotations, VtVec4fArray());
  const VtArray<GfMatrix4d> matrices =
      _GetPrimvar(primvars, HdInstancerTokens->instanceTransforms, VtArray<GfMatrix4d>());
  const size_t count = std::max({translations.size(), rotations.size(), scales.size(),
                                 matrices.size(), static_cast<size_t>(1)});
  data.instanceTransforms.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    glm::mat4 transform(1.0f);
    if (i < translations.size()) {
      transform = glm::translate(transform, _ToVec3(translations[i]));
    }
    if (i < rotations.size()) {
      const GfVec4f& value = rotations[i];
      const glm::quat rotation(value[0], value[1], value[2], value[3]);
      if (glm::length(rotation) > 0.0f) {
        transform *= glm::mat4_cast(glm::normalize(rotation));
      }
    }
    if (i < scales.size()) {
      transform = glm::scale(transform, _ToVec3(scales[i]));
    }
    if (i < matrices.size()) {
      transform *= _ToGlm(matrices[i]);
    }
    data.instanceTransforms.push_back(transform);
  }
  _registration = _session->UpsertInstancer(_primPath, std::move(data));
}

HdWolfiBasisCurves::HdWolfiBasisCurves(HdContainerDataSourceHandle source,
                                       const SdfPath& primPath,
                                       const HdsiPrimManagingSceneIndexObserver* observer,
                                       HdWolfiSession* session)
    : HdWolfiPrimBase(std::move(source), primPath, session) {
  _Sync(observer);
}

HdWolfiBasisCurves::~HdWolfiBasisCurves() {
  _session->RemoveCurve(_primPath, _registration);
}

void HdWolfiBasisCurves::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
                                const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer,
        entry.dirtyLocators.Intersects(HdBasisCurvesSchema::GetDefaultLocator()) ||
            entry.dirtyLocators.Intersects(HdPrimvarsSchema::GetDefaultLocator()));
}

void HdWolfiBasisCurves::_Sync(const HdsiPrimManagingSceneIndexObserver* observer,
                               bool geometryDirty) {
  _source = _GetLatestSource(observer);
  HdWolfiCurveData data;
  data.transform = _ToGlm(
      _GetValue(HdXformSchema::GetFromParent(_source).GetMatrix(), GfMatrix4d(1.0)));
  data.visible =
      _GetValue(HdVisibilitySchema::GetFromParent(_source).GetVisibility(), true);
  data.purpose = HdPurposeSchema::GetFromParent(_source).ResolvePurposeValue();

  data.geometry = _data.geometry;
  data.width = _data.width;
  if (geometryDirty || !data.geometry) {
    auto geometry = std::make_shared<HdWolfiCurveGeometry>();
    const HdBasisCurvesTopologySchema topology =
        HdBasisCurvesSchema::GetFromParent(_source).GetTopology();
    const VtIntArray counts = _GetValue(topology.GetCurveVertexCounts(), VtIntArray());
    geometry->curveVertexCounts.assign(counts.begin(), counts.end());

    const HdPrimvarsSchema primvars = HdPrimvarsSchema::GetFromParent(_source);
    const VtVec3fArray points =
        _GetPrimvar(primvars, HdPrimvarsSchemaTokens->points, VtVec3fArray());
    geometry->points.reserve(points.size());
    for (const GfVec3f& point : points) {
      geometry->points.push_back(_ToVec3(point));
    }
    const VtVec3fArray colors =
        _GetPrimvar(primvars, HdTokens->displayColor, VtVec3fArray());
    for (const GfVec3f& color : colors) {
      geometry->colors.push_back(_ToVec3(color));
    }
    const VtFloatArray widths = _GetPrimvar(primvars, HdTokens->widths, VtFloatArray());
    if (!widths.empty()) {
      data.width = widths.front();
    }
    data.geometry = std::move(geometry);
  }
  _data = data;
  _registration = _session->UpsertCurve(_primPath, std::move(data));
}

PXR_NAMESPACE_CLOSE_SCOPE
