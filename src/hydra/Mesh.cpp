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

// Rebuild positions and normals of `old` for new points, reusing topology,
// triangulation and UVs. Returns null when the full path is required.
std::shared_ptr<HdWolfiMeshGeometry> _UpdatePoints(const HdWolfiMeshGeometry& old,
                                                   const HdPrimvarsSchema& primvars,
                                                   bool normalsDirty) {
  const HdPrimvarSchema pointsPrimvar = primvars.GetPrimvar(HdPrimvarsSchemaTokens->points);
  const VtVec3fArray points3f =
      _GetSampledValue(pointsPrimvar.GetPrimvarValue(), VtVec3fArray());
  const VtVec3dArray points3d =
      points3f.empty() ? _GetSampledValue(pointsPrimvar.GetPrimvarValue(), VtVec3dArray())
                       : VtVec3dArray();
  const size_t count = points3f.empty() ? points3d.size() : points3f.size();
  if (count != old.points.size()) return nullptr;
  const HdPrimvarSchema normalsPrimvar =
      primvars.GetPrimvar(HdPrimvarsSchemaTokens->normals);
  const TfToken interpolation =
      _GetValue(normalsPrimvar.GetInterpolation(), TfToken("vertex"));
  // Face-varying normals need face-vertex corner indices, which only the full
  // path recomputes.
  if (normalsDirty && interpolation == HdPrimvarSchemaTokens->faceVarying) return nullptr;

  auto geometry = std::make_shared<HdWolfiMeshGeometry>(old);
  for (size_t i = 0; i < count; ++i)
    geometry->points[i] = points3f.empty() ? _ToVec3(points3d[i]) : _ToVec3(points3f[i]);
  if (normalsDirty) {
    const VtVec3fArray normals3f =
        _GetSampledValue(normalsPrimvar.GetPrimvarValue(), VtVec3fArray());
    const VtVec3dArray normals3d =
        normals3f.empty() ? _GetSampledValue(normalsPrimvar.GetPrimvarValue(), VtVec3dArray())
                          : VtVec3dArray();
    geometry->normals.clear();
    for (const auto& n : normals3f) geometry->normals.push_back(_ToVec3(n));
    for (const auto& n : normals3d) geometry->normals.push_back(_ToVec3(n));
  }
  // Authored, unchanged normals keep their corner normals. Otherwise rebuild them;
  // indices[c] is the point of corner c in fan-triangulation order.
  if (geometry->normals.empty() || normalsDirty) {
    const auto& indices = geometry->indices;
    const auto& normals = geometry->normals;
    const bool constant = interpolation == HdPrimvarSchemaTokens->constant;
    const bool uniform = interpolation == HdPrimvarSchemaTokens->uniform;
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
      const auto& points = geometry->points;
      glm::vec3 n;
      bool faceNormal = false;
      for (size_t k = 0; k < 3; ++k) {
        const size_t j = constant  ? 0
                         : uniform ? size_t(geometry->triangleFaces[t / 3])
                                   : size_t(indices[t + k]);
        if (j < normals.size()) {
          geometry->cornerNormals[t + k] = normals[j];
          continue;
        }
        // Computed face normal for corners without an authored normal.
        if (!faceNormal) {
          const auto a = points[indices[t]];
          n = glm::cross(points[indices[t + 1]] - a, points[indices[t + 2]] - a);
          n = glm::dot(n, n) > 1e-12f ? glm::normalize(n) : glm::vec3(0, 0, 1);
          faceNormal = true;
        }
        geometry->cornerNormals[t + k] = n;
      }
    }
  }
  geometry->localCenter = glm::vec3(0);
  for (const auto& p : geometry->points) geometry->localCenter += p;
  if (count) geometry->localCenter /= float(count);
  return geometry;
}

}  // namespace

HdWolfiMesh::HdWolfiMesh(HdContainerDataSourceHandle source, const SdfPath& primPath,
                         const HdsiPrimManagingSceneIndexObserver* observer,
                         HdWolfiSession* session)
    : HdWolfiPrimBase(std::move(source), primPath, session) {
  // Initial population also runs in parallel across prims.
  _Queue(observer, _Scope::Geometry);
}

HdWolfiMesh::~HdWolfiMesh() {
  _session->CancelSync(this);
  _session->RemoveMesh(_primPath, _registration);
}

void HdWolfiMesh::_Queue(const HdsiPrimManagingSceneIndexObserver* observer, _Scope scope,
                         bool pointsOnly, bool normalsDirty) {
  _pendingScope = std::max(_pendingScope, scope);
  if (scope == _Scope::Geometry) {
    _pendingPointsOnly = _pendingPointsOnly && pointsOnly;
    _pendingNormals = _pendingNormals || normalsDirty;
  }
  if (_queued) return;
  _queued = true;
  _session->QueueSync(this, [this, observer] {
    const _Scope scope = _pendingScope;
    const bool pointsOnly = _pendingPointsOnly, normals = _pendingNormals;
    _queued = false;
    _pendingScope = _Scope::Transform;
    _pendingPointsOnly = true;
    _pendingNormals = false;
    if (scope == _Scope::Transform)
      _SyncTransform(observer);
    else
      _Sync(observer, scope == _Scope::Geometry, pointsOnly, normals);
  });
}

void HdWolfiMesh::_SyncTransform(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);
  const glm::mat4 transform =
      _ToGlm(_GetValue(HdXformSchema::GetFromParent(_source).GetMatrix(), GfMatrix4d(1.0)));
  if (transform == _data.transform) return;
  if (_session->UpdateMeshTransform(_primPath, transform)) {
    _data.transform = transform;
    return;
  }
  _Sync(observer, false);
}

void HdWolfiMesh::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
                         const HdsiPrimManagingSceneIndexObserver* observer) {
  // Transform-only edits (rigid animation) read just the matrix, in parallel,
  // instead of resyncing every mesh property.
  const auto& xform = HdXformSchema::GetDefaultLocator();
  if (!entry.dirtyLocators.IsEmpty() &&
      std::all_of(entry.dirtyLocators.begin(), entry.dirtyLocators.end(),
                  [&](const HdDataSourceLocator& l) { return l.HasPrefix(xform); })) {
    _Queue(observer, _Scope::Transform);
    return;
  }
  bool geometryDirty = entry.dirtyLocators.Intersects(HdMeshSchema::GetTopologyLocator());
  const auto primvars = HdPrimvarsSchema::GetDefaultLocator();
  // Only points, normals and float2 (UV) primvars affect geometry. Animated
  // custom primvars (common in DCC exports) must not trigger a rebuild.
  TfTokenVector unknown;
  // Points-only edits (deformation) take the fast path in _Sync.
  bool pointsOnly = !geometryDirty, normalsDirty = false;
  for (const auto& locator : entry.dirtyLocators) {
    if (primvars.HasPrefix(locator)) {
      geometryDirty = true;
      pointsOnly = false;
    } else if (locator.HasPrefix(primvars)) {
      const TfToken& name = locator.GetElement(1);
      if (name == HdPrimvarsSchemaTokens->points || name == HdPrimvarsSchemaTokens->normals) {
        geometryDirty = true;
        normalsDirty = normalsDirty || name == HdPrimvarsSchemaTokens->normals;
      } else if (_data.geometry && _data.geometry->cornerUvs.contains(name)) {
        geometryDirty = true;
        pointsOnly = false;
      } else if (name != HdTokens->displayColor) {
        unknown.push_back(name);
      }
    }
  }
  if (!geometryDirty && !unknown.empty()) {
    // A primvar that is float2 now becomes a UV set.
    const HdPrimvarsSchema schema = HdPrimvarsSchema::GetFromParent(_GetLatestSource(observer));
    for (const TfToken& name : unknown)
      if (!_GetSampledValue(schema.GetPrimvar(name).GetPrimvarValue(), VtVec2fArray())
               .empty()) {
        geometryDirty = true;
        pointsOnly = false;
      }
  }
  // Geometry work is deferred and run in parallel; a queued sync also picks up
  // any other edits, so cheap edits wait for it instead of syncing twice.
  if (geometryDirty)
    _Queue(observer, _Scope::Geometry, pointsOnly, normalsDirty);
  else if (_queued)
    _Queue(observer, _Scope::Properties);
  else
    _Sync(observer, false);
}

void HdWolfiMesh::_Sync(const HdsiPrimManagingSceneIndexObserver* observer,
                        bool geometryDirty, bool pointsOnly, bool normalsDirty) {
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
  if (geometryDirty && pointsOnly && meshData.geometry)
    if (auto updated = _UpdatePoints(*meshData.geometry, primvarsSchema, normalsDirty)) {
      meshData.geometry = std::move(updated);
      geometryDirty = false;
    }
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
        // USD's st origin is the image's lower left; the engine samples images
        // stored top row first (v = 0 at the top), like glTF. Flipping v here
        // keeps dome images and the engine's normal-map convention unchanged.
        for (const auto& c : corners) {
          const size_t j = index(interp, c);
          result.push_back(j < uv.size() ? glm::vec2(uv[j][0], 1.f - uv[j][1])
                                         : glm::vec2(0, 1));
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
  // Skip renderer-invisible edits, and send transform-only edits without a
  // revision bump so the engine keeps its geometry and batches.
  const bool sameSurface =
      _registration && meshData.geometry == _data.geometry &&
      meshData.materialPath == _data.materialPath &&
      meshData.displayColor == _data.displayColor && meshData.purpose == _data.purpose &&
      meshData.doubleSided == _data.doubleSided && meshData.visible == _data.visible &&
      meshData.selected == _data.selected;
  if (sameSurface && meshData.transform == _data.transform) return;
  if (sameSurface && _session->UpdateMeshTransform(_primPath, meshData.transform)) {
    _data.transform = meshData.transform;
    return;
  }
  _data = meshData;
  _registration = _session->UpsertMesh(_primPath, std::move(meshData));
}

PXR_NAMESPACE_CLOSE_SCOPE
