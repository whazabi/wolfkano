#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/type.h>
#include <pxr/imaging/hd/pluginRendererUniqueHandle.h>
#include <pxr/imaging/hd/renderer.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/rendererPlugin.h>
#include <pxr/imaging/hd/rendererPluginHandle.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>

#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {

// Support checks must never allocate GPU resources. This probe also exercises
// backend rejection on headless machines without creating an OpenGL context.
class SupportProbeHgi final : public Hgi {
 public:
  SupportProbeHgi(TfToken api, bool supported) : _api(api), _supported(supported) {}

  bool IsBackendSupported() const override { return _supported; }
  const TfToken& GetAPIName() const override { return _api; }
  const HgiCapabilities* GetCapabilities() const override { std::abort(); }
  HgiIndirectCommandEncoder* GetIndirectCommandEncoder() const override { std::abort(); }
  HgiGraphicsCmdsUniquePtr CreateGraphicsCmds(const HgiGraphicsCmdsDesc&) override {
    std::abort();
  }
  HgiBlitCmdsUniquePtr CreateBlitCmds() override { std::abort(); }
  HgiComputeCmdsUniquePtr CreateComputeCmds(const HgiComputeCmdsDesc&) override {
    std::abort();
  }
  HgiSamplerHandle CreateSampler(const HgiSamplerDesc&) override { std::abort(); }
  HgiShaderFunctionHandle CreateShaderFunction(const HgiShaderFunctionDesc&) override {
    std::abort();
  }
  HgiShaderProgramHandle CreateShaderProgram(const HgiShaderProgramDesc&) override {
    std::abort();
  }
  HgiGraphicsPipelineHandle CreateGraphicsPipeline(
      const HgiGraphicsPipelineDesc&) override {
    std::abort();
  }
  HgiComputePipelineHandle CreateComputePipeline(const HgiComputePipelineDesc&) override {
    std::abort();
  }
  void DestroyTexture(HgiTextureHandle*) override { std::abort(); }
  void DestroyTextureView(HgiTextureViewHandle*) override { std::abort(); }
  void DestroySampler(HgiSamplerHandle*) override { std::abort(); }
  void DestroyBuffer(HgiBufferHandle*) override { std::abort(); }
  void DestroyShaderFunction(HgiShaderFunctionHandle*) override { std::abort(); }
  void DestroyShaderProgram(HgiShaderProgramHandle*) override { std::abort(); }
  void DestroyResourceBindings(HgiResourceBindingsHandle*) override { std::abort(); }
  void DestroyGraphicsPipeline(HgiGraphicsPipelineHandle*) override { std::abort(); }
  void DestroyComputePipeline(HgiComputePipelineHandle*) override { std::abort(); }
  void StartFrame() override { std::abort(); }
  void EndFrame() override { std::abort(); }
  void GarbageCollect() override { std::abort(); }

 protected:
  HgiTextureHandle _CreateTexture(const HgiTextureDesc&) override { std::abort(); }
  HgiTextureViewHandle _CreateTextureView(const HgiTextureViewDesc&) override {
    std::abort();
  }
  HgiBufferHandle _CreateBuffer(const HgiBufferDesc&) override { std::abort(); }
  HgiResourceBindingsHandle _CreateResourceBindings(
      const HgiResourceBindingsDesc&) override {
    std::abort();
  }

 private:
  const TfToken _api;
  const bool _supported;
};

HdRendererCreateArgsSchema CreateArgs(bool gpuEnabled, Hgi* hgi = nullptr) {
  return HdRendererCreateArgsSchema(
      HdRendererCreateArgsSchema::Builder()
          .SetGpuEnabled(HdRetainedTypedSampledDataSource<bool>::New(gpuEnabled))
          .SetDrivers(HdRetainedContainerDataSource::New(
              HdRendererCreateArgsSchemaTokens->hgi,
              HdRetainedTypedSampledDataSource<Hgi*>::New(hgi)))
          .Build());
}

bool CheckSupport(const HdRendererPluginHandle& plugin) {
  SupportProbeHgi vulkan(HgiTokens->Vulkan, true);
  SupportProbeHgi openGL(HgiTokens->OpenGL, true);
  SupportProbeHgi unsupportedVulkan(HgiTokens->Vulkan, false);
  const auto rejects = [&](const HdRendererCreateArgsSchema& args, const char* label) {
    std::string reason;
    if (plugin->IsSupported(args, &reason) || reason.empty() ||
        plugin->IsSupported(args, nullptr)) {
      std::cerr << "Support check failed to reject " << label << " with an explanation\n";
      return false;
    }
    return true;
  };
  if (!rejects(CreateArgs(false, &vulkan), "GPU disabled")) return false;
  const auto noDrivers = HdRendererCreateArgsSchema(
      HdRendererCreateArgsSchema::Builder()
          .SetGpuEnabled(HdRetainedTypedSampledDataSource<bool>::New(true))
          .Build());
  for (const auto& args :
       {CreateArgs(true), noDrivers, CreateArgs(true, &openGL),
        CreateArgs(true, &unsupportedVulkan), CreateArgs(true, &vulkan)}) {
    if (!plugin->IsSupported(args)) {
      std::cerr << "WOLFI support depended on the host Hgi driver\n";
      return false;
    }
  }
  std::cout << "PASS: plugin support checks (no GPU required)\n";
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  bool supportOnly = false, headless = false;
  const char* pluginRoot = HD_WOLFI_TEST_PLUGIN_ROOT;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--support-only")
      supportOnly = true;
    else if (arg == "--without-hgi")
      headless = true;
    else
      pluginRoot = argv[i];
  }
  PlugRegistry::GetInstance().RegisterPlugins(pluginRoot);
  if (TfType::FindByName("HdWolfiPlugin").IsUnknown()) {
    std::cerr << "HdWolfiPlugin was not discovered\n";
    return 1;
  }
  HdRendererPluginHandle plugin =
      HdRendererPluginRegistry::GetInstance().GetOrCreateRendererPlugin(
          TfToken("HdWolfiPlugin"));
  if (!plugin) {
    std::cerr << "HdWolfiPlugin could not be instantiated\n";
    return 1;
  }
  if (!CheckSupport(plugin)) {
    return 1;
  }
  if (supportOnly) {
    return 0;
  }
  HgiUniquePtr hgi;
  if (!headless) hgi = Hgi::CreateNamedHgi(HgiTokens->Vulkan);
  if (!headless && (!hgi || !hgi->IsBackendSupported())) {
    std::cout << "SKIP: Vulkan Hgi is unavailable\n";
    return 77;
  }
  const HdRendererCreateArgsSchema args = CreateArgs(true, hgi.get());
  std::string reason;
  if (!plugin->IsSupported(args, &reason)) {
    std::cerr << "HdWolfiPlugin rejected the renderer arguments: " << reason << '\n';
    return 1;
  }
  HdPluginRendererUniqueHandle renderer =
      plugin->CreateRenderer(HdRetainedSceneIndex::New(), args);
  if (!renderer || !renderer->GetLegacyRenderControl()) {
    std::cerr << "HdWolfiPlugin did not create its native renderer\n";
    return 1;
  }
  std::cout << "PASS: WOLFI renderer created "
            << (headless ? "without host Hgi" : "with Vulkan Hgi") << '\n';
  return 0;
}
