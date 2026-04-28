#include "hydra/Renderer.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/rect2i.h>
#include <pxr/base/gf/rotation.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec2i.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/imaging/cameraUtil/framing.h>
#include <pxr/imaging/hd/cameraSchema.h>
#include <pxr/imaging/hd/meshSchema.h>
#include <pxr/imaging/hd/meshTopologySchema.h>
#include <pxr/imaging/hd/primvarSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderPassState.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/xformSchema.h>
#include <pxr/imaging/hdx/tokens.h>

#include <cmath>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

constexpr int kExpectedWidth = 128;
constexpr int kExpectedHeight = 80;
const SdfPath kColorAovPath("/testAov/color");
const SdfPath kDepthAovPath("/testAov/depth");

void PrintError(const std::string& message) { std::cerr << message << std::endl; }

HdContainerDataSourceHandle BuildCameraDataSource() {
  GfMatrix4d cameraMatrix(1.0);
  cameraMatrix.SetTranslate(GfVec3d(0.0, 0.0, 3.5));
  const auto xform = HdXformSchema::Builder()
                         .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(
                             cameraMatrix))
                         .Build();

  const auto camera = HdCameraSchema::Builder()
                          .SetProjection(HdCameraSchema::BuildProjectionDataSource(
                              HdCameraSchemaTokens->perspective))
                          .SetHorizontalAperture(
                              HdRetainedTypedSampledDataSource<float>::New(2.0f))
                          .SetVerticalAperture(
                              HdRetainedTypedSampledDataSource<float>::New(2.0f))
                          .SetFocalLength(
                              HdRetainedTypedSampledDataSource<float>::New(2.5f))
                          .SetClippingRange(
                              HdRetainedTypedSampledDataSource<GfVec2f>::New(
                                  GfVec2f(0.1f, 20.0f)))
                          .Build();

  return HdRetainedContainerDataSource::New(HdXformSchemaTokens->xform, xform,
                                            HdCameraSchemaTokens->camera, camera);
}

HdContainerDataSourceHandle BuildMeshDataSource() {
  GfMatrix4d meshMatrix(1.0);
  meshMatrix.SetRotate(GfRotation(GfVec3d(0.0, 1.0, 0.0), 30.0));
  const auto xform = HdXformSchema::Builder()
                         .SetMatrix(HdRetainedTypedSampledDataSource<GfMatrix4d>::New(
                             meshMatrix))
                         .Build();

  const VtIntArray faceVertexCounts = {4, 4, 4, 4, 4, 4};
  const VtIntArray faceVertexIndices = {
      0, 1, 2, 3,
      4, 5, 6, 7,
      0, 4, 7, 3,
      1, 5, 6, 2,
      3, 2, 6, 7,
      0, 1, 5, 4,
  };
  const auto topology = HdMeshTopologySchema::Builder()
                            .SetFaceVertexCounts(
                                HdRetainedTypedSampledDataSource<VtIntArray>::New(
                                    faceVertexCounts))
                            .SetFaceVertexIndices(
                                HdRetainedTypedSampledDataSource<VtIntArray>::New(
                                    faceVertexIndices))
                            .SetOrientation(HdMeshTopologySchema::BuildOrientationDataSource(
                                HdMeshTopologySchemaTokens->rightHanded))
                            .Build();

  const auto mesh = HdMeshSchema::Builder()
                        .SetTopology(topology)
                        .SetDoubleSided(HdRetainedTypedSampledDataSource<bool>::New(true))
                        .Build();

  const VtVec3fArray points = {
      GfVec3f(-0.75f, -0.75f, -0.75f),
      GfVec3f(0.75f, -0.75f, -0.75f),
      GfVec3f(0.75f, 0.75f, -0.75f),
      GfVec3f(-0.75f, 0.75f, -0.75f),
      GfVec3f(-0.75f, -0.75f, 0.75f),
      GfVec3f(0.75f, -0.75f, 0.75f),
      GfVec3f(0.75f, 0.75f, 0.75f),
      GfVec3f(-0.75f, 0.75f, 0.75f),
  };

  const auto pointsPrimvar = HdPrimvarSchema::Builder()
                                 .SetPrimvarValue(
                                     HdRetainedTypedSampledDataSource<VtVec3fArray>::New(
                                         points))
                                 .SetInterpolation(
                                     HdPrimvarSchema::BuildInterpolationDataSource(
                                         HdPrimvarSchemaTokens->vertex))
                                 .SetRole(HdPrimvarSchema::BuildRoleDataSource(
                                     HdPrimvarSchemaTokens->point))
                                 .Build();

  const TfToken primvarNames[] = {HdPrimvarsSchemaTokens->points};
  HdDataSourceBaseHandle primvarValues[] = {pointsPrimvar};
  const auto primvars =
      HdPrimvarsSchema::BuildRetained(std::size(primvarNames), primvarNames, primvarValues);

  return HdRetainedContainerDataSource::New(HdXformSchemaTokens->xform, xform,
                                            HdMeshSchemaTokens->mesh, mesh,
                                            HdPrimvarsSchemaTokens->primvars, primvars);
}

bool CheckRenderBuffer(HdRenderBuffer* renderBuffer, HdFormat expectedFormat) {
  return renderBuffer && renderBuffer->GetWidth() == kExpectedWidth &&
         renderBuffer->GetHeight() == kExpectedHeight && renderBuffer->GetDepth() == 1 &&
         renderBuffer->GetFormat() == expectedFormat;
}

}  // namespace

int main() {
  HdRetainedSceneIndexRefPtr sceneIndex = HdRetainedSceneIndex::New();
  HdWolfiRenderer renderer(sceneIndex, HdContainerDataSourceHandle());

  HdRetainedSceneIndex::AddedPrimEntries entries;
  entries.push_back({SdfPath("/camera"), HdPrimTypeTokens->camera, BuildCameraDataSource()});
  entries.push_back({SdfPath("/mesh"), HdPrimTypeTokens->mesh, BuildMeshDataSource()});
  sceneIndex->AddPrims(entries);

  HdLegacyRenderControlInterface* const control = renderer.GetLegacyRenderControl();
  if (!control) {
    PrintError("Failed to create the Hydra legacy render control interface.");
    return 1;
  }

  HdRenderPassAovBinding colorBinding;
  colorBinding.aovName = HdAovTokens->color;
  colorBinding.renderBufferId = kColorAovPath;

  HdRenderPassAovBinding depthBinding;
  depthBinding.aovName = HdAovTokens->depth;
  depthBinding.renderBufferId = kDepthAovPath;

  HdRenderPassStateSharedPtr renderPassState = std::make_shared<HdRenderPassState>();
  renderPassState->SetFraming(
      CameraUtilFraming(GfRect2i(GfVec2i(0, 0), kExpectedWidth, kExpectedHeight)));
  renderPassState->SetAovBindings({colorBinding, depthBinding});
  control->SetTaskContextData(HdxTokens->renderPassState, VtValue(renderPassState));

  control->Execute({});
  if (!control->AreTasksConverged({})) {
    PrintError("Hydra render did not converge.");
    return 1;
  }

  HdRenderBuffer* const colorBuffer = control->GetRenderBuffer(kColorAovPath);
  HdRenderBuffer* const depthBuffer = control->GetRenderBuffer(kDepthAovPath);
  if (!CheckRenderBuffer(colorBuffer, HdFormatUNorm8Vec4)) {
    PrintError("Color AOV render buffer dimensions or format were unexpected.");
    return 1;
  }
  if (!CheckRenderBuffer(depthBuffer, HdFormatFloat32)) {
    PrintError("Depth AOV render buffer dimensions or format were unexpected.");
    return 1;
  }

  const float* const depthValues = static_cast<const float*>(depthBuffer->Map());
  if (!depthValues) {
    PrintError("Depth render buffer could not be mapped.");
    return 1;
  }

  bool sawNonClearDepth = false;
  const size_t pixelCount =
      static_cast<size_t>(kExpectedWidth) * static_cast<size_t>(kExpectedHeight);
  for (size_t i = 0; i < pixelCount; ++i) {
    if (std::isfinite(depthValues[i]) && depthValues[i] < 0.999f) {
      sawNonClearDepth = true;
      break;
    }
  }
  depthBuffer->Unmap();

  if (!sawNonClearDepth) {
    PrintError("Depth AOV did not contain any non-clear depth values.");
    return 1;
  }

  return 0;
}
