#include <pxr/base/gf/frustum.h>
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
#include <pxr/imaging/hd/instancerTopologySchema.h>
#include <pxr/imaging/hd/legacyTaskSchema.h>
#include <pxr/imaging/hd/materialConnectionSchema.h>
#include <pxr/imaging/hd/materialNetworkSchema.h>
#include <pxr/imaging/hd/materialNodeParameterSchema.h>
#include <pxr/imaging/hd/materialNodeSchema.h>
#include <pxr/imaging/hd/materialSchema.h>
#include <pxr/imaging/hd/meshSchema.h>
#include <pxr/imaging/hd/meshTopologySchema.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderBufferSchema.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hd/selectionsSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/visibilitySchema.h>
#include <pxr/imaging/hd/xformSchema.h>
#include <pxr/imaging/hdx/aovInputTask.h>
#include <pxr/imaging/hdx/colorCorrectionTask.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/presentTask.h>
#include <pxr/imaging/hdx/renderSetupTask.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/usd/sdf/assetPath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>

#include "hydra/Renderer.h"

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

class MutableSource final : public HdContainerDataSource {
 public:
  HdContainerDataSourceHandle base;
  std::map<TfToken, HdDataSourceBaseHandle> overrides;
  explicit MutableSource(HdContainerDataSourceHandle value) : base(value) {}
  TfTokenVector GetNames() override {
    auto names = base->GetNames();
    for (const auto& [name, value] : overrides)
      if (std::find(names.begin(), names.end(), name) == names.end())
        names.push_back(name);
    return names;
  }
  HdDataSourceBaseHandle Get(const TfToken& name) override {
    auto it = overrides.find(name);
    return it == overrides.end() ? base->Get(name) : it->second;
  }
};

HdContainerDataSourceHandle CameraDataSource(float cameraX = 0) {
  GfMatrix4d transform(1.0);
  transform.SetTranslate(GfVec3d(cameraX, 0.0, 3.5));
  return HdRetainedContainerDataSource::New(
      HdXformSchemaTokens->xform,
      HdXformSchema::Builder()
          .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(transform))
          .Build(),
      HdCameraSchemaTokens->camera,
      HdCameraSchema::Builder()
          .SetProjection(HdCameraSchema::BuildProjectionDataSource(
              HdCameraSchemaTokens->perspective))
          .SetHorizontalAperture(HdRetainedTypedSampledDataSource<float>::New(2.0f))
          .SetVerticalAperture(HdRetainedTypedSampledDataSource<float>::New(2.0f))
          .SetFocalLength(HdRetainedTypedSampledDataSource<float>::New(2.5f))
          .SetClippingRange(HdRetainedTypedSampledDataSource<GfVec2f>::New({0.1f, 20.0f}))
          .Build());
}

HdContainerDataSourceHandle MeshDataSource(float z = .5f,
                                           GfVec3f tint = GfVec3f(.2f, .65f, .9f)) {
  const VtIntArray counts = {4};
  const VtIntArray indices = {0, 1, 2, 3};
  const VtVec3fArray points = {
      {-0.8f, -0.8f, z}, {0.8f, -0.8f, z}, {0.8f, 0.8f, z}, {-0.8f, 0.8f, z}};
  const VtVec3fArray color = {tint};
  const auto topology =
      HdMeshTopologySchema::Builder()
          .SetFaceVertexCounts(HdRetainedTypedSampledDataSource<VtIntArray>::New(counts))
          .SetFaceVertexIndices(
              HdRetainedTypedSampledDataSource<VtIntArray>::New(indices))
          .Build();
  const auto pointPrimvar =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(HdRetainedTypedSampledDataSource<VtVec3fArray>::New(points))
          .SetInterpolation(HdPrimvarSchema::BuildInterpolationDataSource(
              HdPrimvarSchemaTokens->vertex))
          .Build();
  const auto colorPrimvar =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(HdRetainedTypedSampledDataSource<VtVec3fArray>::New(color))
          .SetInterpolation(HdPrimvarSchema::BuildInterpolationDataSource(
              HdPrimvarSchemaTokens->constant))
          .Build();
  const TfToken names[] = {HdPrimvarsSchemaTokens->points, HdTokens->displayColor};
  const HdDataSourceBaseHandle values[] = {pointPrimvar, colorPrimvar};
  return HdRetainedContainerDataSource::New(
      HdMeshSchemaTokens->mesh,
      HdMeshSchema::Builder()
          .SetTopology(topology)
          .SetDoubleSided(HdRetainedTypedSampledDataSource<bool>::New(true))
          .Build(),
      HdPrimvarsSchemaTokens->primvars,
      HdPrimvarsSchema::BuildRetained(2, names, values));
}

HdContainerDataSourceHandle InstancerDataSource(float x, bool visible = true) {
  GfMatrix4d instance(1);
  instance.SetTranslate(GfVec3d(x, 0, .1));
  const auto transforms =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(
              HdRetainedTypedSampledDataSource<VtArray<GfMatrix4d>>::New({instance}))
          .Build();
  HdDataSourceBaseHandle indices = HdRetainedTypedSampledDataSource<VtIntArray>::New({0});
  const auto topology =
      HdInstancerTopologySchema::Builder()
          .SetPrototypes(
              HdRetainedTypedSampledDataSource<VtArray<SdfPath>>::New({kMeshPath}))
          .SetInstanceIndices(HdRetainedSmallVectorDataSource::New(1, &indices))
          .SetMask(HdRetainedTypedSampledDataSource<VtArray<bool>>::New({visible}))
          .Build();
  const TfToken name = HdInstancerTokens->instanceTransforms;
  const HdDataSourceBaseHandle value = transforms;
  return HdRetainedContainerDataSource::New(
      HdInstancerTopologySchemaTokens->instancerTopology, topology,
      HdPrimvarsSchemaTokens->primvars,
      HdPrimvarsSchema::BuildRetained(1, &name, &value));
}

HdContainerDataSourceHandle RenderBufferDataSource(HdFormat format, int width = kWidth,
                                                   int height = kHeight) {
  return HdRetainedContainerDataSource::New(
      HdRenderBufferSchemaTokens->renderBuffer,
      HdRenderBufferSchema::Builder()
          .SetDimensions(
              HdRetainedTypedSampledDataSource<GfVec3i>::New({width, height, 1}))
          .SetFormat(HdRetainedTypedSampledDataSource<HdFormat>::New(format))
          .SetMultiSampled(HdRetainedTypedSampledDataSource<bool>::New(false))
          .Build());
}

HdContainerDataSourceHandle TaskDataSource(int width = kWidth, int height = kHeight,
                                           bool colorOnly = false) {
  HdxRenderTaskParams params;
  params.camera = kCameraPath;
  params.framing =
      CameraUtilFraming(GfRect2i(GfVec2i(0), GfVec2i(width - 1, height - 1)));
  for (const TfToken& name : {HdAovTokens->color, HdAovTokens->depth, HdAovTokens->primId,
                              HdAovTokens->instanceId}) {
    if (colorOnly && name != HdAovTokens->color) continue;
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
  const VtVec3fArray points = {{-0.9f, 0.0f, 0.55f}, {0.9f, 0.0f, 0.55f}};
  const VtVec3fArray colors = {{1.0f, 0.45f, 0.05f}};
  const auto pointPrimvar =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(HdRetainedTypedSampledDataSource<VtVec3fArray>::New(points))
          .SetInterpolation(HdPrimvarSchema::BuildInterpolationDataSource(
              HdPrimvarSchemaTokens->vertex))
          .Build();
  const auto colorPrimvar =
      HdPrimvarSchema::Builder()
          .SetPrimvarValue(HdRetainedTypedSampledDataSource<VtVec3fArray>::New(colors))
          .SetInterpolation(HdPrimvarSchema::BuildInterpolationDataSource(
              HdPrimvarSchemaTokens->constant))
          .Build();
  const TfToken names[] = {HdPrimvarsSchemaTokens->points, HdTokens->displayColor};
  const HdDataSourceBaseHandle values[] = {pointPrimvar, colorPrimvar};
  const auto topology =
      HdBasisCurvesTopologySchema::Builder()
          .SetCurveVertexCounts(HdRetainedTypedSampledDataSource<VtIntArray>::New({2}))
          .SetType(HdRetainedTypedSampledDataSource<TfToken>::New(HdTokens->linear))
          .Build();
  return HdRetainedContainerDataSource::New(
      HdBasisCurvesSchemaTokens->basisCurves,
      HdBasisCurvesSchema::Builder().SetTopology(topology).Build(),
      HdPrimvarsSchemaTokens->primvars,
      HdPrimvarsSchema::BuildRetained(2, names, values));
}

// A UsdLux-style dome light whose network terminal carries the image path.
HdContainerDataSourceHandle DomeLightDataSource(const std::string& file) {
  const TfToken textureFile("texture:file");
  const HdDataSourceBaseHandle parameter =
      HdMaterialNodeParameterSchema::Builder()
          .SetValue(HdRetainedTypedSampledDataSource<SdfAssetPath>::New(
              SdfAssetPath(file, file)))
          .Build();
  const HdDataSourceBaseHandle node =
      HdMaterialNodeSchema::Builder()
          .SetNodeIdentifier(HdRetainedTypedSampledDataSource<TfToken>::New(
              HdPrimTypeTokens->domeLight))
          .SetParameters(HdRetainedContainerDataSource::New(textureFile, parameter))
          .Build();
  const TfToken light("light");
  const HdDataSourceBaseHandle terminal =
      HdMaterialConnectionSchema::Builder()
          .SetUpstreamNodePath(HdRetainedTypedSampledDataSource<TfToken>::New(light))
          .SetUpstreamNodeOutputName(HdRetainedTypedSampledDataSource<TfToken>::New(light))
          .Build();
  const HdDataSourceBaseHandle network =
      HdMaterialNetworkSchema::Builder()
          .SetNodes(HdRetainedContainerDataSource::New(light, node))
          .SetTerminals(HdRetainedContainerDataSource::New(light, terminal))
          .Build();
  const TfToken universal;
  return HdRetainedContainerDataSource::New(
      HdMaterialSchemaTokens->material,
      HdMaterialSchema::BuildRetained(1, &universal, &network));
}

// Write a run-length encoded Radiance image of one color, as image tools do
// (OpenUSD 26.08 Hio misreads flat scanlines). 0.25/0.5/0.75 are exact in RGBE
// with a shared exponent of zero.
std::string WriteUniformHdr() {
  constexpr int width = 16, height = 8;
  const auto path =
      std::filesystem::temp_directory_path() / "hdwolfi-dome-uniform.hdr";
  std::ofstream out(path, std::ios::binary);
  out << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " << height << " +X " << width << "\n";
  for (int y = 0; y < height; ++y) {
    out.put(2).put(2).put(char(width >> 8)).put(char(width & 0xff));
    // One run per channel: count with the high bit set, then the value.
    for (unsigned char value : {0x40, 0x80, 0xc0, 0x80}) out.put(char(0x80 | width)).put(char(value));
  }
  return path.string();
}

template <typename T>
T Stat(const VtDictionary& stats, const char* name) {
  const auto it = stats.find(name);
  return it == stats.end() ? T{} : it->second.UncheckedGet<T>();
}

}  // namespace

int main(int argc, char** argv) {
  const bool headless = argc > 1 && std::string_view(argv[1]) == "--without-hgi";
  HgiUniquePtr hgi;
  if (!headless) hgi = Hgi::CreateNamedHgi(HgiTokens->Vulkan);
  if (!headless && (!hgi || !hgi->IsBackendSupported())) {
    std::cout << "SKIP: Vulkan Hgi is unavailable\n";
    return 77;
  }
  HdRetainedSceneIndexRefPtr sceneIndex = HdRetainedSceneIndex::New();
  auto meshSource = std::make_shared<MutableSource>(MeshDataSource());
  sceneIndex->AddPrims({
      {kCameraPath, HdPrimTypeTokens->camera, CameraDataSource()},
      {kMeshPath, HdPrimTypeTokens->mesh, meshSource},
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
  auto stats = control->GetRenderStats();
  if (!stats["wolfiOwnsVulkanDevice"].IsHolding<bool>() ||
      !stats["wolfiOwnsVulkanDevice"].UncheckedGet<bool>()) {
    std::cerr << "Headless render did not use a WOLFI-owned Vulkan device\n";
    return 1;
  }
  // Disabled presentation must work without any GL context. AOV-input
  // selection must replace (and clear) task-context textures in task order.
  const SdfPath inputPath("/tasks/input"), presentPath("/tasks/present");
  auto taskData = [](const auto& params) {
    using Params = std::decay_t<decltype(params)>;
    return HdRetainedContainerDataSource::New(
        HdLegacyTaskSchemaTokens->task,
        HdLegacyTaskSchema::Builder()
            .SetParameters(HdRetainedTypedSampledDataSource<Params>::New(params))
            .Build());
  };
  HdxAovInputTaskParams input;
  input.aovBufferPath = kAovScope.AppendChild(HdAovTokens->color);
  HdxPresentTaskParams present;
  present.enabled = false;
  sceneIndex->AddPrims({{inputPath, HdPrimTypeTokens->task, taskData(input)},
                        {presentPath, HdPrimTypeTokens->task, taskData(present)}});
  control->Execute({kTaskPath, inputPath, presentPath});
  VtValue resource;
  if (!control->GetTaskContextData(HdAovTokens->color, &resource) ||
      !resource.IsHolding<HgiTextureHandle>() ||
      control->GetTaskContextData(HdAovTokens->depth, &resource)) {
    std::cerr << "AOV input did not select color and clear optional depth\n";
    return 1;
  }
  sceneIndex->AddPrims(
      {{inputPath, HdPrimTypeTokens->task, taskData(HdxAovInputTaskParams())}});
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

  if (headless) {
    sceneIndex->AddPrims(
        {{kTaskPath, HdPrimTypeTokens->task, TaskDataSource(kWidth, kHeight, true)}});
    for (int frame = 0; frame < 12; ++frame) control->Execute({kTaskPath});
    VtValue removed;
    auto burstStats = control->GetRenderStats();
    if (control->GetTaskContextData(HdAovTokens->depth, &removed) ||
        control->GetTaskContextData(HdAovTokens->primId, &removed) ||
        control->GetTaskContextData(HdAovTokens->instanceId, &removed) ||
        !control->AreTasksConverged({kTaskPath}) ||
        burstStats["wolfiSharedImageImports"].UncheckedGet<int64_t>() != 0 ||
        burstStats["wolfiPresentationWaits"].UncheckedGet<int64_t>() != 0) {
      std::cerr << "offscreen burst retained stale AOVs or submitted presentation work\n";
      return 1;
    }
    sceneIndex->AddPrims({{kTaskPath, HdPrimTypeTokens->task, TaskDataSource()}});
    control->Execute({kTaskPath});
  }

  for (const auto& [name, format] : std::array<std::pair<TfToken, HdFormat>, 4>{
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
  const unsigned char* colorData = static_cast<const unsigned char*>(color->Map());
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
    const unsigned char* colorPixels = static_cast<const unsigned char*>(colors->Map());
    int maxColor = 0;
    for (int i = 0; colorPixels && i < kWidth * kHeight * 4; ++i) {
      maxColor = std::max(maxColor, static_cast<int>(colorPixels[i]));
    }
    colors->Unmap();
    const VtDictionary stats = control->GetRenderStats();
    std::cerr << "depth/prim-ID output did not identify the mesh (depth=" << foundGeometry
              << ", color=" << foundColor << ", idPath=" << primPath
              << ", depthRange=" << minDepth << ".." << maxDepth << ", idRange=" << minId
              << ".." << maxId << ", maxColor=" << maxColor
              << ", stats=" << VtValue(stats) << ")\n";
    return 1;
  }

  if (control->GetDefaultAovDescriptor(TfToken("normal")).format != HdFormatInvalid) {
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
  // A large far/near ratio collapses the far homogeneous w in float precision.
  // Pick rays must still originate at the host's OpenGL near plane and remain finite.
  GfFrustum distantFar;
  distantFar.SetPerspective(60., 1., .001, 1e12);
  pickContext.viewMatrix.SetLookAt(GfVec3d(0, 0, 2), GfVec3d(0, 0, .5), GfVec3d(0, 1, 0));
  pickContext.projectionMatrix = distantFar.ComputeProjectionMatrix();
  control->SetTaskContextData(HdxPickTokens->pickParams, VtValue(pickContext));
  control->Execute({kPickTaskPath});
  if (hits.size() != 1 || hits.front().objectId != kMeshPath ||
      std::abs(hits.front().worldSpaceHitPoint[2] - .5) > 1e-4) {
    std::cerr << "Perspective picking failed with a distant far plane\n";
    return 1;
  }

  // Assert behavior, not wall-clock thresholds: camera/state changes must
  // preserve vertex buffers, while a geometry edit uploads just that mesh.
  const auto uploads = [&] {
    return Stat<int64_t>(control->GetRenderStats(), "wolfiSurfaceVertexUploads");
  };
  const auto initialUploads = uploads();
  sceneIndex->AddPrims({{kCameraPath, HdPrimTypeTokens->camera, CameraDataSource(.1f)}});
  control->Execute({kTaskPath});
  GfMatrix4d transform(1);
  transform.SetTranslate(GfVec3d(.15, 0, 0));
  meshSource->overrides[HdXformSchema::GetSchemaToken()] =
      HdXformSchema::Builder()
          .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(transform))
          .Build();
  sceneIndex->DirtyPrims(
      {{kMeshPath, HdDataSourceLocatorSet(HdXformSchema::GetDefaultLocator())}});
  control->Execute({kTaskPath});
  HdDataSourceBaseHandle selection = HdRetainedContainerDataSource::New();
  meshSource->overrides[HdSelectionsSchema::GetSchemaToken()] =
      HdRetainedSmallVectorDataSource::New(1, &selection);
  sceneIndex->DirtyPrims(
      {{kMeshPath, HdDataSourceLocatorSet(HdSelectionsSchema::GetDefaultLocator())}});
  control->Execute({kTaskPath});
  // The selection outline rings the mesh's silhouette; its interior keeps its shading.
  const auto* selectedPixels = static_cast<const unsigned char*>(color->Map());
  const size_t center = (kHeight / 2 * kWidth + kWidth / 2) * 4;
  const auto outline = [&](int x, int y) {
    const auto* p = selectedPixels + (y * kWidth + x) * 4;
    return p[0] > 200 && p[1] > 100 && p[1] < 180 && p[2] < 60;
  };
  bool rowOutlined = false;
  for (int x = 0; selectedPixels && x < kWidth; ++x)
    rowOutlined = rowOutlined || outline(x, kHeight / 2);
  const bool highlighted = rowOutlined && !outline(kWidth / 2, kHeight / 2);
  color->Unmap();
  sceneIndex->AddPrims({{kTaskPath, HdPrimTypeTokens->task, TaskDataSource()}});
  control->Execute({kTaskPath});
  if (uploads() != initialUploads || !highlighted) {
    std::cerr
        << "Camera/transform/selection/settings rebuilt vertices or lost highlighting\n";
    return 1;
  }
  for (bool visible : {false, true}) {
    meshSource->overrides[HdVisibilitySchema::GetSchemaToken()] =
        HdVisibilitySchema::Builder()
            .SetVisibility(HdRetainedTypedSampledDataSource<bool>::New(visible))
            .Build();
    sceneIndex->DirtyPrims(
        {{kMeshPath, HdDataSourceLocatorSet(HdVisibilitySchema::GetDefaultLocator())}});
    control->Execute({kTaskPath});
    if (uploads() != initialUploads) return 1;
    const float* values = static_cast<const float*>(depth->Map());
    const bool covered = values && values[center / 4] < 1.f;
    depth->Unmap();
    if (covered != visible) {
      std::cerr << "Visibility changed cached geometry incorrectly\n";
      return 1;
    }
  }
  meshSource->base = MeshDataSource(.7f);
  meshSource->overrides.erase(HdSelectionsSchema::GetSchemaToken());
  HdDataSourceLocatorSet geometryLocators(
      HdPrimvarsSchema::GetDefaultLocator().Append(HdPrimvarsSchemaTokens->points));
  geometryLocators.insert(HdSelectionsSchema::GetDefaultLocator());
  const auto beforePoints = control->GetRenderStats();
  sceneIndex->DirtyPrims({{kMeshPath, geometryLocators}});
  control->Execute({kTaskPath});
  if (uploads() != initialUploads + 1) {
    std::cerr << "Geometry edit did not upload only the affected mesh\n";
    return 1;
  }
  // A points-only edit takes the queued fast path and patches the batch in place.
  const auto afterPoints = control->GetRenderStats();
  if (Stat<int64_t>(afterPoints, "wolfiPrimSyncs") !=
          Stat<int64_t>(beforePoints, "wolfiPrimSyncs") + 1 ||
      Stat<int64_t>(afterPoints, "wolfiBatchPatches") !=
          Stat<int64_t>(beforePoints, "wolfiBatchPatches") + 1 ||
      Stat<double>(afterPoints, "wolfiBatchFillMs") !=
          Stat<double>(beforePoints, "wolfiBatchFillMs")) {
    std::cerr << "Points edit rebuilt batches instead of patching them\n";
    return 1;
  }
  const float* beforeDepth = static_cast<const float*>(depth->Map());
  const float expectedNearDepth = beforeDepth ? beforeDepth[center / 4] : -99;
  depth->Unmap();
  const auto* beforeColor = static_cast<const unsigned char*>(color->Map());
  const GfVec3i expectedNearColor =
      beforeColor
          ? GfVec3i(beforeColor[center], beforeColor[center + 1], beforeColor[center + 2])
          : GfVec3i(-1);
  color->Unmap();
  // A farther mesh drawn later must not overwrite nearest color/ID output.
  const SdfPath backPath("/zBack");
  sceneIndex->AddPrims(
      {{backPath, HdPrimTypeTokens->mesh, MeshDataSource(.1f, GfVec3f(1, 0, 0))}});
  control->Execute({kTaskPath});
  const auto* overlap = static_cast<const unsigned char*>(color->Map());
  const GfVec3i actualColor =
      overlap ? GfVec3i(overlap[center], overlap[center + 1], overlap[center + 2])
              : GfVec3i(-1);
  // Untextured meshes share the reference gray material. Compare to the
  // receiver's prior shaded output; displayColor no longer identifies a mesh.
  const bool nearestColor = overlap && actualColor == expectedNearColor;
  color->Unmap();
  auto* primIds = control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->primId));
  auto* instanceIds =
      control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->instanceId));
  const auto* idData = static_cast<const int*>(primIds->Map());
  const int actualId = idData ? idData[center / 4] : -99;
  const bool nearestId = idData && idData[center / 4] == 1;
  primIds->Unmap();
  const auto* instanceData = static_cast<const int*>(instanceIds->Map());
  const int actualInstance = instanceData ? instanceData[center / 4] : -99;
  const bool instanceIdCorrect = instanceData && instanceData[center / 4] == -1;
  instanceIds->Unmap();
  const float* afterDepth = static_cast<const float*>(depth->Map());
  const float observedDepth = afterDepth ? afterDepth[center / 4] : -99;
  depth->Unmap();
  if (!nearestColor || !nearestId || !instanceIdCorrect ||
      observedDepth != expectedNearDepth) {
    std::cerr << "MRT depth/ID prepass lost nearest-surface ordering: color="
              << actualColor << ", prim=" << actualId << ", instance=" << actualInstance
              << ", depth=" << observedDepth << ", before=" << expectedNearDepth << "\n";
    return 1;
  }
  sceneIndex->RemovePrims({backPath});
  control->Execute({kTaskPath});
  if (Stat<int>(control->GetRenderStats(), "wolfiSurfaceMeshes") != 1) return 1;

  // Instance transform updates must retain prototype and instance vertices;
  // the combined ID pass must still report a positive instance identity.
  const SdfPath instancerPath("/instances");
  auto instancerSource = std::make_shared<MutableSource>(InstancerDataSource(.1f));
  sceneIndex->AddPrims({{instancerPath, HdPrimTypeTokens->instancer, instancerSource}});
  control->Execute({kTaskPath});
  const auto instanceUploads = uploads();
  auto checkInstance = [&](int expected) {
    const auto* data = static_cast<const int*>(instanceIds->Map());
    const bool valid = data && data[center / 4] == expected;
    instanceIds->Unmap();
    return valid;
  };
  if (!checkInstance(0)) {
    std::cerr << "MRT did not write instance ID\n";
    return 1;
  }
  instancerSource->base = InstancerDataSource(-.1f);
  sceneIndex->DirtyPrims(
      {{instancerPath, HdDataSourceLocatorSet(HdPrimvarsSchema::GetDefaultLocator())}});
  control->Execute({kTaskPath});
  if (uploads() != instanceUploads || !checkInstance(0)) {
    std::cerr << "Instance transform rebuilt vertices or lost identity\n";
    return 1;
  }
  instancerSource->base = InstancerDataSource(-.1f, false);
  sceneIndex->DirtyPrims(
      {{instancerPath,
        HdDataSourceLocatorSet(HdInstancerTopologySchema::GetDefaultLocator())}});
  control->Execute({kTaskPath});
  if (uploads() != instanceUploads || !checkInstance(-1)) return 1;
  sceneIndex->RemovePrims({instancerPath});
  control->Execute({kTaskPath});
  if (Stat<int>(control->GetRenderStats(), "wolfiSurfaceMeshes") != 1) return 1;

  const VtDictionary beforeDirty = control->GetRenderStats();
  const int64_t sceneVersion = Stat<int64_t>(beforeDirty, "wolfiSceneVersion");
  sceneIndex->DirtyPrims({{kMeshPath, HdDataSourceLocatorSet::UniversalSet()}});
  control->Execute({kTaskPath});
  const VtDictionary afterDirty = control->GetRenderStats();
  if (control->GetRprimPathFromPrimId(1) != kMeshPath ||
      Stat<int64_t>(afterDirty, "wolfiSceneVersion") <= sceneVersion) {
    std::cerr << "dirty notification lost the stable prim ID\n";
    return 1;
  }

  sceneIndex->AddPrims({{kCurvePath, HdPrimTypeTokens->basisCurves, CurveDataSource()}});
  control->Execute({kTaskPath});
  if (Stat<int>(control->GetRenderStats(), "wolfiCurves") != 1) {
    std::cerr << "basis-curves overlay was not ingested\n";
    return 1;
  }

  const auto curveUploads =
      Stat<int64_t>(control->GetRenderStats(), "wolfiCurveVertexUploads");
  sceneIndex->AddPrims({{kCameraPath, HdPrimTypeTokens->camera, CameraDataSource()}});
  control->Execute({kTaskPath});
  if (Stat<int64_t>(control->GetRenderStats(), "wolfiCurveVertexUploads") != curveUploads)
    return 1;

  constexpr int resizedWidth = 64;
  constexpr int resizedHeight = 48;
  sceneIndex->AddPrims({
      {kAovScope.AppendChild(HdAovTokens->color), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatUNorm8Vec4, resizedWidth, resizedHeight)},
      {kAovScope.AppendChild(HdAovTokens->depth), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatFloat32, resizedWidth, resizedHeight)},
      {kAovScope.AppendChild(HdAovTokens->primId), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatInt32, resizedWidth, resizedHeight)},
      {kAovScope.AppendChild(HdAovTokens->instanceId), HdPrimTypeTokens->renderBuffer,
       RenderBufferDataSource(HdFormatInt32, resizedWidth, resizedHeight)},
      {kTaskPath, HdPrimTypeTokens->task, TaskDataSource(resizedWidth, resizedHeight)},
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
  for (const auto& name : {HdAovTokens->primId, HdAovTokens->instanceId}) {
    auto* buffer = control->GetRenderBuffer(kAovScope.AppendChild(name));
    const int* values = static_cast<const int*>(buffer->Map());
    bool stale = !values;
    for (int i = 0; values && i < resizedWidth * resizedHeight; ++i)
      stale = stale || values[i] != -1;
    buffer->Unmap();
    if (stale) {
      std::cerr << "Empty scene retained stale ID output\n";
      return 1;
    }
  }

  // A textured dome is visible behind the (now empty) scene.
  const SdfPath domePath("/dome");
  const auto domeImage = WriteUniformHdr();
  sceneIndex->AddPrims(
      {{domePath, HdPrimTypeTokens->domeLight, DomeLightDataSource(domeImage)}});
  auto centerColor = [&](SdfPathVector tasks = {kTaskPath}) {
    control->Execute(tasks);
    auto* buffer = control->GetRenderBuffer(kAovScope.AppendChild(HdAovTokens->color));
    const auto* data = static_cast<const unsigned char*>(buffer->Map());
    std::array<int, 3> rgb{-1, -1, -1};
    if (data) {
      const auto* center = data + (resizedHeight / 2 * resizedWidth + resizedWidth / 2) * 4;
      rgb = {center[0], center[1], center[2]};
    }
    buffer->Unmap();
    return rgb;
  };
  auto background = centerColor();
  if (std::abs(background[0] - 64) > 1 || std::abs(background[1] - 128) > 1 ||
      std::abs(background[2] - 191) > 1) {
    std::cerr << "Dome image background incorrect: " << background[0] << ","
              << background[1] << "," << background[2] << "\n";
    return 1;
  }
  // usdview's default sRGB color correction is applied to the linear output.
  const SdfPath correctionPath("/tasks/colorCorrection");
  HdxColorCorrectionTaskParams correction;
  correction.colorCorrectionMode = HdxColorCorrectionTokens->sRGB;
  sceneIndex->AddPrims(
      {{correctionPath, HdPrimTypeTokens->task,
        HdRetainedContainerDataSource::New(
            HdLegacyTaskSchemaTokens->task,
            HdLegacyTaskSchema::Builder()
                .SetParameters(
                    HdRetainedTypedSampledDataSource<HdxColorCorrectionTaskParams>::New(
                        correction))
                .Build())}});
  background = centerColor({kTaskPath, correctionPath});
  if (std::abs(background[0] - 137) > 2 || std::abs(background[1] - 188) > 2 ||
      std::abs(background[2] - 225) > 2) {
    std::cerr << "sRGB color correction incorrect: " << background[0] << ","
              << background[1] << "," << background[2] << "\n";
    return 1;
  }
  sceneIndex->RemovePrims({correctionPath});
  control->SetRenderSetting(TfToken("wolfi:domeBackground"), VtValue(false));
  // Without the background the default dark clear color shows instead.
  background = centerColor();
  if (background[1] > 40 || background[2] > 60) {
    std::cerr << "Disabled dome background was still drawn: " << background[0] << ","
              << background[1] << "," << background[2] << "\n";
    return 1;
  }
  control->SetRenderSetting(TfToken("wolfi:domeBackground"), VtValue(true));
  sceneIndex->RemovePrims({domePath});
  std::filesystem::remove(domeImage);
  std::cout << "PASS: Vulkan AOV rendering, no-reupload state changes, MRT "
               "overlap/instance IDs, resync, picking, resize, clearing and dome image\n";
  return 0;
}
