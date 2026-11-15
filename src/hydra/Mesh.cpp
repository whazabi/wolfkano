#include "Mesh.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/imaging/hd/materialBindingSchema.h>
#include <pxr/imaging/hd/materialBindingsSchema.h>
#include <pxr/imaging/hd/purposeSchema.h>
#include <pxr/imaging/hd/selectionsSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/visibilitySchema.h>

#include <algorithm>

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

template <typename T>
T _GetValue(const std::shared_ptr<HdTypedSampledDataSource<T>>& source,
            const T& fallback) {
  return source ? source->GetTypedValue(0.0f) : fallback;
}

template <typename T>
T _GetSampledValue(const HdSampledDataSourceHandle& source, const T& fallback) {
  if (source) {
    // Flattened indexed primvars expose the sampled base interface rather than
    // HdTypedSampledDataSource<T>; inspect their VtValue as well.
    const VtValue value = source->GetValue(0.0f);
    if (value.IsHolding<T>()) return value.UncheckedGet<T>();
  }
  return fallback;
}

glm::vec3 _ToVec3(const GfVec3f& value) { return {value[0], value[1], value[2]}; }
glm::vec3 _ToVec3(const GfVec3d& value) {
  return {static_cast<float>(value[0]), static_cast<float>(value[1]),
          static_cast<float>(value[2])};
}

bool _Triangulate(const VtIntArray& counts, const VtIntArray& indices, size_t pointCount,
                  bool leftHanded, std::vector<uint32_t>& outIndices) {
  size_t cursor = 0;
  for (const int faceVertexCount : counts) {
    if (faceVertexCount < 0 ||
        cursor + static_cast<size_t>(faceVertexCount) > indices.size()) {
      outIndices.clear();
      return false;
    }
    if (faceVertexCount < 3) {
      cursor += static_cast<size_t>(std::max(faceVertexCount, 0));
      continue;
    }

    for (int i = 1; i + 1 < faceVertexCount; ++i) {
      const int raw0 = indices[cursor];
      const int raw1 = indices[cursor + i];
      const int raw2 = indices[cursor + i + 1];
      if (raw0 < 0 || raw1 < 0 || raw2 < 0 || static_cast<size_t>(raw0) >= pointCount ||
          static_cast<size_t>(raw1) >= pointCount ||
          static_cast<size_t>(raw2) >= pointCount) {
        outIndices.clear();
        return false;
      }
      const uint32_t i0 = static_cast<uint32_t>(raw0);
      const uint32_t i1 = static_cast<uint32_t>(raw1);
      const uint32_t i2 = static_cast<uint32_t>(raw2);

      if (leftHanded) {
        outIndices.push_back(i0);
        outIndices.push_back(i2);
        outIndices.push_back(i1);
      } else {
        outIndices.push_back(i0);
        outIndices.push_back(i1);
        outIndices.push_back(i2);
      }
    }

    cursor += static_cast<size_t>(faceVertexCount);
  }
  return cursor == indices.size();
}

}  // namespace

HdWolfiMesh::HdWolfiMesh(HdContainerDataSourceHandle source, const SdfPath& primPath,
                         const HdsiPrimManagingSceneIndexObserver* observer,
                         HdWolfiSession* session)
    : HdWolfiPrimBase(std::move(source), primPath, session) {
  _Sync(observer);
}

HdWolfiMesh::~HdWolfiMesh() { _session->RemoveMesh(_primPath, _registration); }

void HdWolfiMesh::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
                         const HdsiPrimManagingSceneIndexObserver* observer) {
  bool geometryDirty = entry.dirtyLocators.Intersects(HdMeshSchema::GetTopologyLocator());
  const auto primvars = HdPrimvarsSchema::GetDefaultLocator();
  for (const auto& locator : entry.dirtyLocators) {
    if (primvars.HasPrefix(locator) ||
        (locator.HasPrefix(primvars) && locator.GetElement(1) != HdTokens->displayColor))
      geometryDirty = true;
  }
  _Sync(observer, geometryDirty);
}

void HdWolfiMesh::_Sync(const HdsiPrimManagingSceneIndexObserver* observer,
                        bool geometryDirty) {
  _source = _GetLatestSource(observer);

  HdWolfiMeshData meshData;

  const HdXformSchema xformSchema = HdXformSchema::GetFromParent(_source);
  meshData.transform = _ToGlm(_GetValue(xformSchema.GetMatrix(), GfMatrix4d(1.0)));

  const HdMeshSchema meshSchema = HdMeshSchema::GetFromParent(_source);
  meshData.doubleSided = _GetValue(meshSchema.GetDoubleSided(), false);
  meshData.visible =
      _GetValue(HdVisibilitySchema::GetFromParent(_source).GetVisibility(), true);
  meshData.purpose = HdPurposeSchema::GetFromParent(_source).ResolvePurposeValue();
  meshData.selected = HdSelectionsSchema::GetFromParent(_source).GetNumElements() > 0;

  const HdPrimvarsSchema primvarsSchema = HdPrimvarsSchema::GetFromParent(_source);

  const HdPrimvarSchema displayColorPrimvar =
      primvarsSchema.GetPrimvar(HdTokens->displayColor);
  const VtVec3fArray displayColors =
      _GetSampledValue(displayColorPrimvar.GetPrimvarValue(), VtVec3fArray());
  if (!displayColors.empty()) {
    meshData.displayColor = _ToVec3(displayColors.front());
  }

  meshData.geometry = _data.geometry;
  if (geometryDirty || !meshData.geometry) {
    auto geometry = std::make_shared<HdWolfiMeshGeometry>();
    const HdMeshTopologySchema topologySchema = meshSchema.GetTopology();
    const VtIntArray faceVertexCounts =
        _GetValue(topologySchema.GetFaceVertexCounts(), VtIntArray());
    const VtIntArray faceVertexIndices =
        _GetValue(topologySchema.GetFaceVertexIndices(), VtIntArray());
    const TfToken orientation = _GetValue(topologySchema.GetOrientation(),
                                          HdMeshTopologySchemaTokens->rightHanded);
    const HdPrimvarSchema pointsPrimvar =
        primvarsSchema.GetPrimvar(HdPrimvarsSchemaTokens->points);
    const VtVec3fArray points3f =
        _GetSampledValue(pointsPrimvar.GetPrimvarValue(), VtVec3fArray());
    const VtVec3dArray points3d =
        points3f.empty()
            ? _GetSampledValue(pointsPrimvar.GetPrimvarValue(), VtVec3dArray())
            : VtVec3dArray();
    geometry->points.reserve(points3f.empty() ? points3d.size() : points3f.size());
    for (const GfVec3f& point : points3f) {
      geometry->points.push_back(_ToVec3(point));
    }
    for (const GfVec3d& point : points3d) {
      geometry->points.push_back(_ToVec3(point));
    }

    const HdPrimvarSchema normalsPrimvar =
        primvarsSchema.GetPrimvar(HdPrimvarsSchemaTokens->normals);
    const VtVec3fArray normals3f =
        _GetSampledValue(normalsPrimvar.GetPrimvarValue(), VtVec3fArray());
    const VtVec3dArray normals3d =
        normals3f.empty()
            ? _GetSampledValue(normalsPrimvar.GetPrimvarValue(), VtVec3dArray())
            : VtVec3dArray();
    geometry->normals.reserve(normals3f.empty() ? normals3d.size() : normals3f.size());
    for (const GfVec3f& normal : normals3f) {
      geometry->normals.push_back(_ToVec3(normal));
    }
    for (const GfVec3d& normal : normals3d) {
      geometry->normals.push_back(_ToVec3(normal));
    }

    _Triangulate(faceVertexCounts, faceVertexIndices, geometry->points.size(),
                 orientation == HdMeshTopologySchemaTokens->leftHanded,
                 geometry->indices);
    const auto binding =
        HdMaterialBindingsSchema::GetFromParent(_source).GetMaterialBinding();
    meshData.materialPath = _GetValue(binding.GetPath(), SdfPath());
    // Keep corner order aligned with fan triangulation, including handedness.
    struct Corner {
      size_t point, face, corner;
    };
    std::vector<Corner> corners;
    size_t cursor = 0;
    if (!geometry->indices.empty())
      for (size_t face = 0; face < faceVertexCounts.size(); ++face) {
        const int count = faceVertexCounts[face];
        for (int i = 1; i + 1 < count; ++i) {
          geometry->triangleFaces.push_back(int(face));
          const bool left = orientation == HdMeshTopologySchemaTokens->leftHanded;
          for (int k : {0, left ? i + 1 : i, left ? i : i + 1})
            corners.push_back(
                {size_t(faceVertexIndices[cursor + k]), face, cursor + size_t(k)});
        }
        cursor += size_t(count);
      }
    auto index = [](const TfToken& interpolation, const Corner& c) -> size_t {
      if (interpolation == HdPrimvarSchemaTokens->constant) return 0;
      if (interpolation == HdPrimvarSchemaTokens->uniform) return c.face;
      if (interpolation == HdPrimvarSchemaTokens->faceVarying) return c.corner;
      return c.point;
    };
    const auto normalInterp =
        _GetValue(normalsPrimvar.GetInterpolation(), TfToken("vertex"));
    for (size_t t = 0; t + 2 < corners.size(); t += 3) {
      const auto a = geometry->points[corners[t].point];
      const auto b = geometry->points[corners[t + 1].point];
      const auto c = geometry->points[corners[t + 2].point];
      auto n = glm::cross(b - a, c - a);
      n = glm::dot(n, n) > 1e-12f ? glm::normalize(n) : glm::vec3(0, 0, 1);
      for (size_t k = 0; k < 3; ++k) {
        const size_t j = index(normalInterp, corners[t + k]);
        geometry->cornerNormals.push_back(
            j < geometry->normals.size() ? geometry->normals[j] : n);
      }
    }
    if (const auto container = primvarsSchema.GetContainer())
      for (const auto& name : container->GetNames()) {
        const auto pv = primvarsSchema.GetPrimvar(name);
        const auto uv = _GetSampledValue(pv.GetPrimvarValue(), VtVec2fArray());
        if (uv.empty()) continue;
        const auto interp = _GetValue(pv.GetInterpolation(), TfToken("vertex"));
        auto& result = geometry->cornerUvs[name];
        result.reserve(corners.size());
        for (const auto& c : corners) {
          const size_t j = index(interp, c);
          result.push_back(j < uv.size() ? glm::vec2(uv[j][0], uv[j][1]) : glm::vec2(0));
        }
      }
    for (const auto& p : geometry->points) geometry->localCenter += p;
    if (!geometry->points.empty())
      geometry->localCenter /= float(geometry->points.size());
    meshData.geometry = std::move(geometry);
  }
  const auto binding =
      HdMaterialBindingsSchema::GetFromParent(_source).GetMaterialBinding();
  meshData.materialPath = _GetValue(binding.GetPath(), SdfPath());
  _data = meshData;
  _registration = _session->UpsertMesh(_primPath, std::move(meshData));
}

PXR_NAMESPACE_CLOSE_SCOPE
