#include "Mesh.h"

#include <algorithm>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>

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
T _GetSampledValue(const HdSampledDataSourceHandle& source, const T& fallback) {
  if (const auto typed = std::dynamic_pointer_cast<HdTypedSampledDataSource<T>>(source)) {
    return typed->GetTypedValue(0.0f);
  }
  return fallback;
}

glm::vec3 _ToVec3(const GfVec3f& value) { return {value[0], value[1], value[2]}; }
glm::vec3 _ToVec3(const GfVec3d& value) {
  return {static_cast<float>(value[0]), static_cast<float>(value[1]),
          static_cast<float>(value[2])};
}

glm::vec2 _ToVec2(const GfVec2f& value) { return {value[0], value[1]}; }
glm::vec2 _ToVec2(const GfVec2d& value) {
  return {static_cast<float>(value[0]), static_cast<float>(value[1])};
}

void _ComputeBounds(HdWolfiMeshData& mesh) {
  if (mesh.points.empty()) {
    mesh.minAabb = glm::vec3(0.0f);
    mesh.maxAabb = glm::vec3(0.0f);
    return;
  }

  mesh.minAabb = mesh.points.front();
  mesh.maxAabb = mesh.points.front();
  for (const glm::vec3& point : mesh.points) {
    mesh.minAabb = glm::min(mesh.minAabb, point);
    mesh.maxAabb = glm::max(mesh.maxAabb, point);
  }
}

void _Triangulate(const VtIntArray& counts, const VtIntArray& indices, bool leftHanded,
                  std::vector<uint32_t>& outIndices) {
  size_t cursor = 0;
  for (const int faceVertexCount : counts) {
    if (faceVertexCount < 3) {
      cursor += static_cast<size_t>(std::max(faceVertexCount, 0));
      continue;
    }

    for (int i = 1; i + 1 < faceVertexCount; ++i) {
      const uint32_t i0 = static_cast<uint32_t>(indices[cursor]);
      const uint32_t i1 = static_cast<uint32_t>(indices[cursor + i]);
      const uint32_t i2 = static_cast<uint32_t>(indices[cursor + i + 1]);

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
}

SdfPath _GetMaterialBindingPath(HdContainerDataSourceHandle source) {
  const HdMaterialBindingsSchema bindings = HdMaterialBindingsSchema::GetFromParent(source);
  const HdMaterialBindingSchema binding = bindings.GetMaterialBinding(HdTokens->full);
  if (const HdPathDataSourceHandle pathSource = binding.GetPath()) {
    return pathSource->GetTypedValue(0.0f);
  }

  const HdMaterialBindingSchema previewBinding = bindings.GetMaterialBinding(HdTokens->preview);
  if (const HdPathDataSourceHandle pathSource = previewBinding.GetPath()) {
    return pathSource->GetTypedValue(0.0f);
  }

  return SdfPath();
}

}  // namespace

HdWolfiMesh::HdWolfiMesh(HdContainerDataSourceHandle source, const SdfPath& primPath,
                         const HdsiPrimManagingSceneIndexObserver* observer,
                         HdWolfiSession* renderParam)
    : HdWolfiPrimBase(std::move(source), primPath, renderParam) {
  _Sync(observer);
}

HdWolfiMesh::~HdWolfiMesh() { _renderParam->RemoveMesh(_primPath); }

void HdWolfiMesh::_Dirty(const HdSceneIndexObserver::DirtiedPrimEntry&,
                         const HdsiPrimManagingSceneIndexObserver* observer) {
  _Sync(observer);
}

void HdWolfiMesh::_Sync(const HdsiPrimManagingSceneIndexObserver* observer) {
  _source = _GetLatestSource(observer);

  HdWolfiMeshData meshData;

  const HdXformSchema xformSchema = HdXformSchema::GetFromParent(_source);
  meshData.transform = _ToGlm(_GetValue(xformSchema.GetMatrix(), GfMatrix4d(1.0)));

  const HdMeshSchema meshSchema = HdMeshSchema::GetFromParent(_source);
  const HdMeshTopologySchema topologySchema = meshSchema.GetTopology();
  const VtIntArray faceVertexCounts =
      _GetValue(topologySchema.GetFaceVertexCounts(), VtIntArray());
  const VtIntArray faceVertexIndices =
      _GetValue(topologySchema.GetFaceVertexIndices(), VtIntArray());
  const TfToken orientation =
      _GetValue(topologySchema.GetOrientation(), HdMeshTopologySchemaTokens->rightHanded);
  meshData.doubleSided = _GetValue(meshSchema.GetDoubleSided(), false);

  const HdPrimvarsSchema primvarsSchema = HdPrimvarsSchema::GetFromParent(_source);

  const HdPrimvarSchema pointsPrimvar =
      primvarsSchema.GetPrimvar(HdPrimvarsSchemaTokens->points);
  const VtVec3fArray points3f =
      _GetSampledValue(pointsPrimvar.GetPrimvarValue(), VtVec3fArray());
  const VtVec3dArray points3d =
      points3f.empty() ? _GetSampledValue(pointsPrimvar.GetPrimvarValue(), VtVec3dArray())
                       : VtVec3dArray();
  meshData.points.reserve(points3f.empty() ? points3d.size() : points3f.size());
  for (const GfVec3f& point : points3f) {
    meshData.points.push_back(_ToVec3(point));
  }
  for (const GfVec3d& point : points3d) {
    meshData.points.push_back(_ToVec3(point));
  }

  const HdPrimvarSchema normalsPrimvar =
      primvarsSchema.GetPrimvar(HdPrimvarsSchemaTokens->normals);
  const VtVec3fArray normals3f =
      _GetSampledValue(normalsPrimvar.GetPrimvarValue(), VtVec3fArray());
  const VtVec3dArray normals3d =
      normals3f.empty() ? _GetSampledValue(normalsPrimvar.GetPrimvarValue(), VtVec3dArray())
                        : VtVec3dArray();
  meshData.normals.reserve(normals3f.empty() ? normals3d.size() : normals3f.size());
  for (const GfVec3f& normal : normals3f) {
    meshData.normals.push_back(_ToVec3(normal));
  }
  for (const GfVec3d& normal : normals3d) {
    meshData.normals.push_back(_ToVec3(normal));
  }

  const HdPrimvarSchema stPrimvar = primvarsSchema.GetPrimvar(TfToken("st"));
  const VtVec2fArray texcoords2f =
      _GetSampledValue(stPrimvar.GetPrimvarValue(), VtVec2fArray());
  const VtVec2dArray texcoords2d =
      texcoords2f.empty() ? _GetSampledValue(stPrimvar.GetPrimvarValue(), VtVec2dArray())
                          : VtVec2dArray();
  meshData.texcoords.reserve(texcoords2f.empty() ? texcoords2d.size() : texcoords2f.size());
  for (const GfVec2f& uv : texcoords2f) {
    meshData.texcoords.push_back(_ToVec2(uv));
  }
  for (const GfVec2d& uv : texcoords2d) {
    meshData.texcoords.push_back(_ToVec2(uv));
  }

  _Triangulate(faceVertexCounts, faceVertexIndices,
               orientation == HdMeshTopologySchemaTokens->leftHanded, meshData.indices);
  meshData.materialId = _GetMaterialBindingPath(_source);
  _ComputeBounds(meshData);

  _renderParam->UpsertMesh(_primPath, std::move(meshData));
}

PXR_NAMESPACE_CLOSE_SCOPE
