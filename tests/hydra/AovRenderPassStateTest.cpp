#include "hydra/Renderer.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/rect2i.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/imaging/hd/basisCurvesSchema.h>
#include <pxr/imaging/hd/basisCurvesTopologySchema.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/legacyTaskSchema.h>
#include <pxr/imaging/hd/meshSchema.h>
#include <pxr/imaging/hd/meshTopologySchema.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderBufferSchema.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/xformSchema.h>
#include <pxr/imaging/hdx/renderSetupTask.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/aovInputTask.h>
#include <pxr/imaging/hdx/presentTask.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

constexpr int kWidth = 128;
constexpr int kHeight = 80;
const SdfPath kCameraPath("/camera");
const SdfPath kMeshPath("/mesh");
const SdfPath kTaskPath("/tasks/render");
const SdfPath kPickTaskPath("/tasks/pick");
const SdfPath kAovScope("/tasks/aov");
const SdfPath kCurvePath("/editor/selectionOutline");

HdContainerDataSourceHandle CameraDataSource() {
  GfMatrix4d transform(1.0);
  transform.SetTranslate(GfVec3d(0.0, 0.0, 3.5));
  return HdRetainedContainerDataSource::New(
      HdXformSchemaTokens->xform,
      HdXformSchema::Builder()
          .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(transform))
          .Build(),
      HdCameraSchemaTokens->camera,
      HdCameraSchema::Builder()
          .SetProjection(HdCameraSchema::BuildProjectionDataSource(
              HdCameraSchemaTokens->perspective))
          .SetHorizontalAperture(
              HdRetainedTypedSampledDataSource<float>::New(2.0f))
          .SetVerticalAperture(
              HdRetainedTypedSampledDataSource<float>::New(2.0f))
          .SetFocalLength(HdRetainedTypedSampledDataSource<float>::New(2.5f))
          .SetClippingRange(
              HdRetainedTypedSampledDataSource<GfVec2f>::New({0.1f, 20.0f}))
          .Build());
}

HdContainerDataSourceHandle MeshDataSource() {
  const VtIntArray counts = {4};
  const VtIntArray indices = {0, 1, 2, 3};
  const VtVec3fArray points = {
      {-0.8f, -0.8f, 0.5f}, {0.8f, -0.8f, 0.5f},
      {0.8f, 0.8f, 0.5f}, {-0.8f, 0.8f, 0.5f}};
  const VtVec3fArray color = {{0.2f, 0.65f, 0.9f}};
  const auto topology =
      HdMeshTopologySchema::Builder()
          .SetFaceVertexCounts(
              HdRetainedTypedSampledDataSource<VtIntArray>::New(counts))
          .SetFaceVertexIndices(
              HdRetainedTypedSampledDataSource<VtIntArray>::New(indices))
          .Build();
  const auto pointPrimvar =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(
              HdRetainedTypedSampledDataSource<VtVec3fArray>::New(points))
          .SetInterpolation(HdPrimvarSchema::BuildInterpolationDataSource(
              HdPrimvarSchemaTokens->vertex))
          .Build();
  const auto colorPrimvar =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(
              HdRetainedTypedSampledDataSource<VtVec3fArray>::New(color))
          .SetInterpolation(HdPrimvarSchema::BuildInterpolationDataSource(
              HdPrimvarSchemaTokens->constant))
          .Build();
  const TfToken names[] = {HdPrimvarsSchemaTokens->points,
                           HdTokens->displayColor};
  const HdDataSourceBaseHandle values[] = {pointPrimvar, colorPrimvar};
  return HdRetainedContainerDataSource::New(
      HdMeshSchemaTokens->mesh,
      HdMeshSchema::Builder().SetTopology(topology).SetDoubleSided(
          HdRetainedTypedSampledDataSource<bool>::New(true)).Build(),
      HdPrimvarsSchemaTokens->primvars,
      HdPrimvarsSchema::BuildRetained(2, names, values));
}

HdContainerDataSourceHandle RenderBufferDataSource(HdFormat format,
                                                   int width = kWidth,
                                                   int height = kHeight) {
  return HdRetainedContainerDataSource::New(
      HdRenderBufferSchemaTokens->renderBuffer,
      HdRenderBufferSchema::Builder()
          .SetDimensions(HdRetainedTypedSampledDataSource<GfVec3i>::New(
              {width, height, 1}))
          .SetFormat(HdRetainedTypedSampledDataSource<HdFormat>::New(format))
          .SetMultiSampled(
              HdRetainedTypedSampledDataSource<bool>::New(false))
          .Build());
}

HdContainerDataSourceHandle TaskDataSource(int width = kWidth,
                                           int height = kHeight) {
  HdxRenderTaskParams params;
  params.camera = kCameraPath;
  params.framing = CameraUtilFraming(
      GfRect2i(GfVec2i(0), GfVec2i(width - 1, height - 1)));
  for (const TfToken& name : {HdAovTokens->color, HdAovTokens->depth,
                              HdAovTokens->primId, HdAovTokens->instanceId}) {
    HdRenderPassAovBinding binding;
    binding.aovName = name;
    binding.renderBufferId = kAovScope.AppendChild(name);
    params.aovBindings.push_back(binding);
  }
  const HdRprimCollection collection(HdTokens->geometry,
                                     HdReprSelector(HdReprTokens->hull));
  return HdRetainedContainerDataSource::New(
      HdLegacyTaskSchemaTokens->task,
      HdLegacyTaskSchema::Builder()
          .SetParameters(
              HdRetainedTypedSampledDataSource<HdxRenderTaskParams>::New(params))
          .SetCollection(
              HdRetainedTypedSampledDataSource<HdRprimCollection>::New(collection))
          .Build());
}

HdContainerDataSourceHandle PickTaskDataSource() {
  return HdRetainedContainerDataSource::New(
      HdLegacyTaskSchemaTokens->task,
      HdLegacyTaskSchema::Builder()
          .SetParameters(HdRetainedTypedSampledDataSource<HdxPickTaskParams>::New(
              HdxPickTaskParams()))
          .Build());
}

HdContainerDataSourceHandle CurveDataSource() {
  const VtVec3fArray points = {{-0.9f, 0.0f, 0.55f},
                               {0.9f, 0.0f, 0.55f}};
  const VtVec3fArray colors = {{1.0f, 0.45f, 0.05f}};
  const auto pointPrimvar =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(
              HdRetainedTypedSampledDataSource<VtVec3fArray>::New(points))
          .SetInterpolation(HdPrimvarSchema::BuildInterpolationDataSource(
              HdPrimvarSchemaTokens->vertex))
          .Build();
  const auto colorPrimvar =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(
              HdRetainedTypedSampledDataSource<VtVec3fArray>::New(colors))
          .SetInterpolation(HdPrimvarSchema::BuildInterpolationDataSource(
              HdPrimvarSchemaTokens->constant))
          .Build();
  const TfToken names[] = {HdPrimvarsSchemaTokens->points,
                           HdTokens->displayColor};
  const HdDataSourceBaseHandle values[] = {pointPrimvar, colorPrimvar};
  const auto topology =
      HdBasisCurvesTopologySchema::Builder()
          .SetCurveVertexCounts(
              HdRetainedTypedSampledDataSource<VtIntArray>::New({2}))
          .SetType(HdRetainedTypedSampledDataSource<TfToken>::New(
              HdTokens->linear))
          .Build();
  return HdRetainedContainerDataSource::New(
      HdBasisCurvesSchemaTokens->basisCurves,
      HdBasisCurvesSchema::Builder().SetTopology(topology).Build(),
      HdPrimvarsSchemaTokens->primvars,
      HdPrimvarsSchema::BuildRetained(2, names, values));
}

template <typename T>
T Stat(const VtDictionary& stats, const char* name) {
  const auto it = stats.find(name);
  return it == stats.end() ? T{} : it->second.UncheckedGet<T>();
}

}  // namespace

int main() {
  HgiUniquePtr hgi = Hgi::CreateNamedHgi(HgiTokens->Vulkan);
  if (!hgi || !hgi->IsBackendSupported()) {
    std::cout << "SKIP: Vulkan Hgi is unavailable\n";
    return 77;
  }
  HdRetainedSceneIndexRefPtr sceneIndex = HdRetainedSceneIndex::New();
  sceneIndex->AddPrims({
      {kCameraPath, HdPrimTypeTokens->camera, CameraDataSource()},
      {kMeshPath, HdPrimTypeTokens->mesh, MeshDataSource()},
      {kAovScope.AppendChild(HdAovTokens->color), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatUNorm8Vec4)},
      {kAovScope.AppendChild(HdAovTokens->depth), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatFloat32)},
      {kAovScope.AppendChild(HdAovTokens->primId), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatInt32)},
      {kAovScope.AppendChild(HdAovTokens->instanceId), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatInt32)},
      {kTaskPath, HdPrimTypeTokens->task, TaskDataSource()},
      {kPickTaskPath, HdPrimTypeTokens->task, PickTaskDataSource()},
  });

  const HdContainerDataSourceHandle args =
      HdRendererCreateArgsSchema::Builder()
          .SetGpuEnabled(HdRetainedTypedSampledDataSource<bool>::New(true))
          .SetDrivers(HdRetainedContainerDataSource::New(
              HdRendererCreateArgsSchemaTokens->hgi,
              HdRetainedTypedSampledDataSource<Hgi*>::New(hgi.get())))
          .Build();
  HdWolfiRenderer renderer(sceneIndex, args);
  HdLegacyRenderControlInterface* control = renderer.GetLegacyRenderControl();
  control->Execute({kTaskPath});
  // Disabled presentation must work without any GL context. AOV-input
  // selection must replace (and clear) task-context textures in task order.
  const SdfPath inputPath("/tasks/input"), presentPath("/tasks/present");
  auto taskData = [](const auto& params) {
    using Params = std::decay_t<decltype(params)>;
    return HdRetainedContainerDataSource::New(
        HdLegacyTaskSchemaTokens->task,
        HdLegacyTaskSchema::Builder().SetParameters(
            HdRetainedTypedSampledDataSource<Params>::New(params)).Build());
  };
  HdxAovInputTaskParams input;
  input.aovBufferPath = kAovScope.AppendChild(HdAovTokens->color);
  HdxPresentTaskParams present;
  present.enabled = false;
  sceneIndex->AddPrims({
      {inputPath, HdPrimTypeTokens->task, taskData(input)},
      {presentPath, HdPrimTypeTokens->task, taskData(present)}});
  control->Execute({kTaskPath, inputPath, presentPath});
  VtValue resource;
  if (!control->GetTaskContextData(HdAovTokens->color, &resource) ||
      !resource.IsHolding<HgiTextureHandle>() ||
      control->GetTaskContextData(HdAovTokens->depth, &resource)) {
    std::cerr << "AOV input did not select color and clear optional depth\n";
    return 1;
  }
  sceneIndex->AddPrims({{inputPath, HdPrimTypeTokens->task,
                        taskData(HdxAovInputTaskParams())}});
  control->Execute({inputPath, presentPath});
  if (control->GetTaskContextData(HdAovTokens->color, &resource)) {
    std::cerr << "AOV input retained a stale texture\n";
    return 1;
  }
  control->Execute({kTaskPath});
  if (!control->AreTasksConverged({kTaskPath})) {
    std::cerr << "render did not converge\n";
    return 1;
  }

  for (const auto& [name, format] :
       std::array<std::pair<TfToken, HdFormat>, 4>{
           std::pair{HdAovTokens->color, HdFormatUNorm8Vec4},
           std::pair{HdAovTokens->depth, HdFormatFloat32},
           std::pair{HdAovTokens->primId, HdFormatInt32},
           std::pair{HdAovTokens->instanceId, HdFormatInt32}}) {
    HdRenderBuffer* buffer = control->GetRenderBuffer(kAovScope.AppendChild(name));
    VtValue texture;
    if (!buffer || buffer->GetWidth() != kWidth || buffer->GetHeight() != kHeight ||
        buffer->GetFormat() != format ||
        !buffer->GetResource(false).IsHolding<HgiTextureHandle>() ||
        !control->GetTaskContextData(name, &texture) ||
        !texture.IsHolding<HgiTextureHandle>()) {
      std::cerr << "invalid AOV: " << name << '\n';
      return 1;
    }
  }

  HdRenderBuffer* depth =
      control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->depth));
  HdRenderBuffer* color =
      control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->color));
  const unsigned char* colorData =
      static_cast<const unsigned char*>(color->Map());
  bool foundColor = false;
  for (int i = 0; colorData && i < kWidth * kHeight; ++i) {
    const unsigned char* pixel = colorData + i * 4;
    foundColor = foundColor || pixel[0] > 40 || pixel[1] > 40 || pixel[2] > 40;
  }
  color->Unmap();
  const float* pixels = static_cast<const float*>(depth->Map());
  bool foundGeometry = false;
  float minDepth = std::numeric_limits<float>::infinity();
  float maxDepth = -std::numeric_limits<float>::infinity();
  for (int i = 0; pixels && i < kWidth * kHeight; ++i) {
    foundGeometry = foundGeometry || (std::isfinite(pixels[i]) && pixels[i] < 1.0f);
    if (std::isfinite(pixels[i])) {
      minDepth = std::min(minDepth, pixels[i]);
      maxDepth = std::max(maxDepth, pixels[i]);
    }
  }
  depth->Unmap();
  const SdfPath primPath = control->GetRprimPathFromPrimId(1);
  if (!foundColor || !foundGeometry || primPath != kMeshPath) {
    HdRenderBuffer* ids =
        control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->primId));
    const int* idPixels = static_cast<const int*>(ids->Map());
    int minId = std::numeric_limits<int>::max();
    int maxId = std::numeric_limits<int>::min();
    for (int i = 0; idPixels && i < kWidth * kHeight; ++i) {
      minId = std::min(minId, idPixels[i]);
      maxId = std::max(maxId, idPixels[i]);
    }
    ids->Unmap();
    HdRenderBuffer* colors =
        control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->color));
    const unsigned char* colorPixels =
        static_cast<const unsigned char*>(colors->Map());
    int maxColor = 0;
    for (int i = 0; colorPixels && i < kWidth * kHeight * 4; ++i) {
      maxColor = std::max(maxColor, static_cast<int>(colorPixels[i]));
    }
    colors->Unmap();
    const VtDictionary stats = control->GetRenderStats();
    std::cerr << "depth/prim-ID output did not identify the mesh (depth="
              << foundGeometry << ", color=" << foundColor
              << ", idPath=" << primPath
              << ", depthRange=" << minDepth << ".." << maxDepth
              << ", idRange=" << minId << ".." << maxId
              << ", maxColor=" << maxColor
              << ", stats=" << VtValue(stats) << ")\n";
    return 1;
  }

  if (control->GetDefaultAovDescriptor(TfToken("normal")).format !=
      HdFormatInvalid) {
    std::cerr << "unsupported AOV was advertised as renderable\n";
    return 1;
  }

  HdxPickHitVector hits;
  HdxPickTaskContextParams pickContext;
  pickContext.viewMatrix = GfMatrix4d(1.0);
  pickContext.projectionMatrix = GfMatrix4d(1.0);
  pickContext.resolveMode = HdxPickTokens->resolveNearestToCamera;
  pickContext.collection =
      HdRprimCollection(HdTokens->geometry, HdReprSelector(HdReprTokens->hull));
  pickContext.outHits = &hits;
  control->SetTaskContextData(HdxPickTokens->pickParams, VtValue(pickContext));
  control->Execute({kPickTaskPath});
  if (hits.size() != 1 || hits.front().objectId != kMeshPath ||
      hits.front().instanceIndex != -1 ||
      std::abs(hits.front().worldSpaceHitPoint[2] - 0.5) > 1e-4) {
    std::cerr << "CPU picking did not return the transformed mesh\n";
    return 1;
  }

  const VtDictionary beforeDirty = control->GetRenderStats();
  const int64_t sceneVersion = Stat<int64_t>(beforeDirty, "wolfiSceneVersion");
  sceneIndex->DirtyPrims(
      {{kMeshPath, HdDataSourceLocatorSet::UniversalSet()}});
  control->Execute({kTaskPath});
  const VtDictionary afterDirty = control->GetRenderStats();
  if (control->GetRprimPathFromPrimId(1) != kMeshPath ||
      Stat<int64_t>(afterDirty, "wolfiSceneVersion") <= sceneVersion) {
    std::cerr << "dirty notification lost the stable prim ID\n";
    return 1;
  }

  sceneIndex->AddPrims(
      {{kCurvePath, HdPrimTypeTokens->basisCurves, CurveDataSource()}});
  control->Execute({kTaskPath});
  if (Stat<int>(control->GetRenderStats(), "wolfiCurves") != 1) {
    std::cerr << "basis-curves overlay was not ingested\n";
    return 1;
  }

  constexpr int resizedWidth = 64;
  constexpr int resizedHeight = 48;
  sceneIndex->AddPrims({
      {kAovScope.AppendChild(HdAovTokens->color), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatUNorm8Vec4, resizedWidth, resizedHeight)},
      {kAovScope.AppendChild(HdAovTokens->depth), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatFloat32, resizedWidth, resizedHeight)},
      {kAovScope.AppendChild(HdAovTokens->primId), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatInt32, resizedWidth, resizedHeight)},
      {kAovScope.AppendChild(HdAovTokens->instanceId),
       HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatInt32, resizedWidth, resizedHeight)},
      {kTaskPath, HdPrimTypeTokens->task,
       TaskDataSource(resizedWidth, resizedHeight)},
  });
  control->Execute({kTaskPath});
  color = control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->color));
  if (!color || color->GetWidth() != resizedWidth ||
      color->GetHeight() != resizedHeight) {
    std::cerr << "AOV resize was not applied\n";
    return 1;
  }

  sceneIndex->RemovePrims({kMeshPath});
  control->Execute({kTaskPath});
  depth = control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->depth));
  pixels = static_cast<const float*>(depth->Map());
  bool staleDepth = false;
  for (int i = 0; pixels && i < resizedWidth * resizedHeight; ++i) {
    staleDepth = staleDepth || !std::isfinite(pixels[i]) || pixels[i] < 1.0f;
  }
  depth->Unmap();
  if (staleDepth || !control->GetRprimPathFromPrimId(1).IsEmpty() ||
      Stat<int>(control->GetRenderStats(), "wolfiMeshes") != 0) {
    std::cerr << "mesh removal left stale scene or depth data\n";
    return 1;
  }
  std::cout << "PASS: Vulkan AOV rendering, resync, picking, resize, and clearing\n";
  return 0;
}
