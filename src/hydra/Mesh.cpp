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
#include <cmath>
#include <pxr/base/gf/matrix4f.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/vt/types.h>

#include "SkinningSceneIndex.h"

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

VtValue _InputValue(const HdContainerDataSourceHandle& container, const TfToken& name) {
  const auto sampled = HdSampledDataSource::Cast(container ? container->Get(name) : nullptr);
  return sampled ? sampled->GetValue(0.0f) : VtValue();
}

template <typename T>
T _Input(const HdContainerDataSourceHandle& container, const TfToken& name, const T& fallback) {
  const VtValue value = _InputValue(container, name);
  return value.IsHolding<T>() ? value.UncheckedGet<T>() : fallback;
}

// The skinning inputs that stay fixed while the skeleton animates.
std::shared_ptr<HdWolfiSkinData> _ReadSkin(const HdContainerDataSourceHandle& bind,
                                           size_t pointCount) {
  const auto& t = HdWolfiSkinningTokens;
  auto skin = std::make_shared<HdWolfiSkinData>();
  const VtVec2fArray influences = _Input(bind, t->influences, VtVec2fArray());
  skin->influencesPerPoint = _Input(bind, t->numInfluencesPerComponent, 0);
  skin->constantInfluences = _Input(bind, t->hasConstantInfluences, false);
  skin->geomBindTransform =
      _ToGlm(GfMatrix4d(_Input(bind, t->geomBindXform, GfMatrix4f(1.0f))));
  const size_t stride = size_t(std::max(skin->influencesPerPoint, 0));
  const size_t needed = skin->constantInfluences ? stride : stride * pointCount;
  // UsdSkel's CPU kernel leaves points at rest when influences are malformed.
  if (stride == 0 || influences.size() < needed) {
    skin->influencesPerPoint = 0;
  } else {
    skin->influences.reserve(needed);
    std::vector<bool> used;
    for (size_t i = 0; i < needed; ++i) {
      const GfVec2f& influence = influences[i];
      skin->influences.emplace_back(influence[0], influence[1]);
      const int joint = int(influence[0]);
      if (influence[1] == 0.0f || joint < 0) continue;
      if (size_t(joint) >= used.size()) used.resize(size_t(joint) + 1, false);
      used[size_t(joint)] = true;
    }
    for (size_t joint = 0; joint < used.size(); ++joint)
      if (used[joint]) skin->joints.push_back(uint32_t(joint));
  }
  const VtVec4fArray offsets = _Input(bind, t->blendShapeOffsets, VtVec4fArray());
  const VtVec2iArray ranges = _Input(bind, t->blendShapeOffsetRanges, VtVec2iArray());
  skin->blendShapeOffsets.reserve(offsets.size());
  for (const GfVec4f& offset : offsets)
    skin->blendShapeOffsets.emplace_back(offset[0], offset[1], offset[2], offset[3]);
  skin->blendShapeOffsetRanges.reserve(ranges.size());
  for (const GfVec2i& range : ranges) {
    const int begin = std::clamp(range[0], 0, int(offsets.size()));
    const int end = std::clamp(range[1], begin, int(offsets.size()));
    skin->blendShapeOffsetRanges.emplace_back(begin, end);
    float reach = 0.0f;
    for (int i = begin; i < end; ++i)
      reach += glm::length(glm::vec3(skin->blendShapeOffsets[size_t(i)]));
    skin->blendShapeReach = std::max(skin->blendShapeReach, reach);
  }
  return skin;
}

// Joint matrices that take rest points to prim-local space, following
// UsdSkelImaging's ext computation: geomBind, then the joint's skinning
// transform, then skel-local to prim-local.
std::shared_ptr<HdWolfiSkinPose> _ReadPose(const HdContainerDataSourceHandle& pose,
                                           const HdWolfiSkinData& skin) {
  const auto& t = HdWolfiSkinningTokens;
  auto result = std::make_shared<HdWolfiSkinPose>();
  const VtMatrix4fArray xforms = _Input(pose, t->skinningXforms, VtMatrix4fArray());
  const GfMatrix4d skelToPrim = _Input(pose, t->skelLocalToWorld, GfMatrix4d(1.0)) *
                                _Input(pose, t->primWorldToLocal, GfMatrix4d(1.0));
  const glm::mat4 post = _ToGlm(skelToPrim);
  result->joints.reserve(xforms.size());
  for (const GfMatrix4f& xform : xforms)
    result->joints.push_back(post * _ToGlm(GfMatrix4d(xform)) * skin.geomBindTransform);
  const VtFloatArray weights = _Input(pose, t->blendShapeWeights, VtFloatArray());
  result->blendShapeWeights.assign(weights.begin(), weights.end());
  return result;
}

bool _SamePose(const std::shared_ptr<const HdWolfiSkinPose>& a,
               const std::shared_ptr<const HdWolfiSkinPose>& b) {
  if (a == b) return true;
  return a && b && a->joints == b->joints && a->blendShapeWeights == b->blendShapeWeights;
}

// UsdSkel drops authored normals of skinned meshes. Use smooth, area-weighted
// point normals like Storm's fallback; the GPU pass skins them with the points.
void _ComputeSmoothNormals(HdWolfiMeshGeometry& geometry) {
  geometry.normals.assign(geometry.points.size(), glm::vec3(0.0f));
  for (size_t i = 0; i + 2 < geometry.indices.size(); i += 3) {
    const uint32_t a = geometry.indices[i], b = geometry.indices[i + 1],
                   c = geometry.indices[i + 2];
    const glm::vec3 n = glm::cross(geometry.points[b] - geometry.points[a],
                                   geometry.points[c] - geometry.points[a]);
    geometry.normals[a] += n;
    geometry.normals[b] += n;
    geometry.normals[c] += n;
  }
  for (auto& n : geometry.normals)
    n = glm::dot(n, n) > 1e-24f ? glm::normalize(n) : glm::vec3(0, 0, 1);
}

struct _Skinning {
  HdContainerDataSourceHandle bind, pose;
  explicit operator bool() const { return bind && pose; }
};
_Skinning _GetSkinning(const HdContainerDataSourceHandle& source) {
  const auto container = HdContainerDataSource::Cast(
      source ? source->Get(HdWolfiSkinningTokens->wolfiSkinning) : nullptr);
  if (!container) return {};
  return {HdContainerDataSource::Cast(container->Get(HdWolfiSkinningTokens->bind)),
          HdContainerDataSource::Cast(container->Get(HdWolfiSkinningTokens->pose))};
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
    else if (scope == _Scope::Pose)
      _SyncPose(observer);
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

void HdWolfiMesh::_SyncPose(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);
  const _Skinning skinning = _GetSkinning(_source);
  if (!skinning || !_data.skin) {
    _Sync(observer, true);
    return;
  }
  const glm::mat4 transform =
      _ToGlm(_GetValue(HdXformSchema::GetFromParent(_source).GetMatrix(), GfMatrix4d(1.0)));
  if (transform != _data.transform) {
    if (!_session->UpdateMeshTransform(_primPath, transform)) {
      _Sync(observer, false);
      return;
    }
    _data.transform = transform;
  }
  auto pose = _ReadPose(skinning.pose, *_data.skin);
  if (_SamePose(pose, _data.pose)) return;
  if (!_session->UpdateMeshPose(_primPath, pose)) {
    _Sync(observer, false);
    return;
  }
  _data.pose = std::move(pose);
}

void HdWolfiMesh::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry& entry,
                         const HdsiPrimManagingSceneIndexObserver* observer) {
  // Transform-only edits (rigid animation) read just the matrix, in parallel,
  // instead of resyncing every mesh property.
  const auto& xform = HdXformSchema::GetDefaultLocator();
  static const HdDataSourceLocator skinning(HdWolfiSkinningTokens->wolfiSkinning);
  static const HdDataSourceLocator pose = skinning.Append(HdWolfiSkinningTokens->pose);
  if (!entry.dirtyLocators.IsEmpty() &&
      std::all_of(entry.dirtyLocators.begin(), entry.dirtyLocators.end(),
                  [&](const HdDataSourceLocator& l) {
                    return l.HasPrefix(xform) || l.HasPrefix(pose);
                  })) {
    // Skeletal animation only updates joint matrices; geometry stays.
    _Queue(observer, entry.dirtyLocators.Intersects(pose) ? _Scope::Pose : _Scope::Transform);
    return;
  }
  bool geometryDirty = entry.dirtyLocators.Intersects(HdMeshSchema::GetTopologyLocator());
  // New skinning bind data (rest points, influences, blend shapes): rebuild.
  bool skinDirty = false;
  for (const auto& locator : entry.dirtyLocators)
    if (locator.HasPrefix(skinning) ? !locator.HasPrefix(pose) : skinning.HasPrefix(locator))
      skinDirty = true;
  if (skinDirty) geometryDirty = true;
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
  if (skinDirty) pointsOnly = false;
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

  const _Skinning skinning = _GetSkinning(_source);
  // Skinned geometry is the rest pose; pose changes never rebuild it.
  if (skinning && geometryDirty && pointsOnly && _data.geometry && _data.skin) geometryDirty = false;
  const bool geometryRebuilt = geometryDirty || !_data.geometry;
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
    if (skinning && geometry->normals.empty()) _ComputeSmoothNormals(*geometry);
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
  if (skinning && meshData.geometry) {
    meshData.skin = geometryRebuilt || !_data.skin
                        ? _ReadSkin(skinning.bind, meshData.geometry->points.size())
                        : _data.skin;
    meshData.pose = _ReadPose(skinning.pose, *meshData.skin);
    if (_SamePose(meshData.pose, _data.pose)) meshData.pose = _data.pose;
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
      meshData.selected == _data.selected && meshData.skin == _data.skin;
  if (sameSurface) {
    const bool transformOk = meshData.transform == _data.transform ||
                             _session->UpdateMeshTransform(_primPath, meshData.transform);
    if (transformOk) _data.transform = meshData.transform;
    const bool poseOk = transformOk && (meshData.pose == _data.pose ||
                                        _session->UpdateMeshPose(_primPath, meshData.pose));
    if (poseOk) {
      _data.pose = meshData.pose;
      return;
    }
  }
  _data = meshData;
  _registration = _session->UpsertMesh(_primPath, std::move(meshData));
}

PXR_NAMESPACE_CLOSE_SCOPE
