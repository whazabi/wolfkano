#include <pxr/base/gf/frustum.h>
#include <pxr/base/plug/registry.h>
#include <pxr/imaging/garch/glApi.h>
#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/legacyRenderControlInterface.h>
#include <pxr/imaging/hd/legacyTaskSchema.h>
#include <pxr/imaging/hd/renderer.h>
#include <pxr/imaging/hd/rendererCreateArgsSchema.h>
#include <pxr/imaging/hd/rendererPlugin.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hdx/aovInputTask.h>
#include <pxr/imaging/hdx/pickTask.h>
#include <pxr/imaging/hdx/presentTask.h>
#include <pxr/imaging/hdx/renderSetupTask.h>
#include <pxr/imaging/hgi/hgi.h>
#include <pxr/imaging/hgi/tokens.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usdImaging/usdImagingGL/engine.h>
#include <pxr/usdImaging/usdImagingGL/renderParams.h>

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>

// Include GLX after OpenUSD types because Xlib defines Bool as a macro.
#include <GL/glx.h>

PXR_NAMESPACE_USING_DIRECTIVE

namespace {
constexpr int width = 96;
constexpr int height = 64;

void Require(bool result, const char* message) {
  if (!result) throw std::runtime_error(message);
}

class GLContext {
 public:
  explicit GLContext(Display* display) : _display(display) {
    const int attributes[] = {GLX_DRAWABLE_TYPE, GLX_PBUFFER_BIT, GLX_RENDER_TYPE,
                              GLX_RGBA_BIT, None};
    int count = 0;
    GLXFBConfig* configs =
        glXChooseFBConfig(display, DefaultScreen(display), attributes, &count);
    if (count > 0) {
      _context = glXCreateNewContext(display, configs[0], GLX_RGBA_TYPE, nullptr, True);
      const int size[] = {GLX_PBUFFER_WIDTH, width, GLX_PBUFFER_HEIGHT, height, None};
      if (_context) _pbuffer = glXCreatePbuffer(display, configs[0], size);
    }
    if (configs) XFree(configs);
  }
  ~GLContext() {
    if (glXGetCurrentContext() == _context) DoneCurrent();
    if (_pbuffer) glXDestroyPbuffer(_display, _pbuffer);
    if (_context) glXDestroyContext(_display, _context);
  }
  void DoneCurrent() const { glXMakeContextCurrent(_display, None, None, nullptr); }
  bool MakeCurrent() const {
    return _context && _pbuffer &&
           glXMakeContextCurrent(_display, _pbuffer, _pbuffer, _context);
  }

 private:
  Display* _display;
  GLXContext _context = nullptr;
  GLXPbuffer _pbuffer = 0;
};

bool IsQuad(const std::vector<unsigned char>& pixels, size_t center) {
  const auto* pixel = &pixels[center];
  if (std::max({pixel[0], pixel[1], pixel[2]}) > 20 && pixels[0] == 0 && pixels[1] == 0 &&
      pixels[2] == 0)
    return true;
  std::cerr << "center RGB = " << int(pixel[0]) << ',' << int(pixel[1]) << ','
            << int(pixel[2]) << ", corner RGB = " << int(pixels[0]) << ','
            << int(pixels[1]) << ',' << int(pixels[2]) << '\n';
  return false;
}

void VerifyContext(UsdImagingGLEngine& engine, const UsdPrim& root,
                   const GfFrustum& camera) {
  GLuint framebuffer = 0, textures[2]{}, sentinelFramebuffer = 0, vao = 0,
         unpackBuffer = 0;
  glCreateFramebuffers(1, &framebuffer);
  glCreateFramebuffers(1, &sentinelFramebuffer);
  glCreateTextures(GL_TEXTURE_2D, 2, textures);
  glTextureStorage2D(textures[0], 1, GL_RGBA8, width, height);
  glTextureStorage2D(textures[1], 1, GL_DEPTH_COMPONENT32F, width, height);
  glNamedFramebufferTexture(framebuffer, GL_COLOR_ATTACHMENT0, textures[0], 0);
  glNamedFramebufferTexture(framebuffer, GL_DEPTH_ATTACHMENT, textures[1], 0);
  glNamedFramebufferTexture(sentinelFramebuffer, GL_COLOR_ATTACHMENT0, textures[0], 0);
  Require(glCheckNamedFramebufferStatus(framebuffer, GL_FRAMEBUFFER) ==
              GL_FRAMEBUFFER_COMPLETE,
          "incomplete presentation framebuffer");
  glCreateVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, sentinelFramebuffer);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, textures[1]);
  glCreateBuffers(1, &unpackBuffer);
  glNamedBufferStorage(unpackBuffer, 8, nullptr, 0);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackBuffer);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, width + 8);

  engine.SetPresentationOutput(HgiTokens->OpenGL, VtValue(uint32_t(framebuffer)));
  engine.SetRenderBufferSize(GfVec2i(width, height));
  engine.SetRenderViewport(GfVec4d(0, 0, width, height));
  engine.SetCameraState(camera.ComputeViewMatrix(), camera.ComputeProjectionMatrix());
  UsdImagingGLRenderParams params;
  params.colorCorrectionMode = TfToken("disabled");
  params.clearColor = GfVec4f(0, 0, 0, 1);
  engine.SetEnablePresentation(false);
  const auto disabledBefore = engine.GetRenderStats();
  engine.Render(root, params);
  const auto disabled = engine.GetRenderStats();
  for (const char* key : {"wolfiPresentationCopies", "wolfiPresentationStaging",
                          "wolfiPresentationWaits"}) {
    const auto before = disabledBefore.find(key);
    const auto expected =
        before == disabledBefore.end() ? 0 : before->second.Get<int64_t>();
    Require(VtDictionaryGet<int64_t>(disabled, key) == expected,
            "disabled presentation submitted work");
  }

  const auto color = engine.GetAovTexture(HdAovTokens->color);
  Require(bool(color), "GetAovTexture() returned no host OpenGL texture");
  std::vector<unsigned char> pixels(width * height * 4);
  constexpr size_t upper = width * (3 * height / 4) + width / 2;
  constexpr size_t lower = width * (height / 4) + width / 2;
  const auto isBackground = [&](size_t index) {
    return std::all_of(&pixels[index * 4], &pixels[index * 4] + 3,
                       [](unsigned char channel) { return channel == 0; });
  };
  glGetTextureImage(color->GetRawResource(), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.size(),
                    pixels.data());
  Require(IsQuad(pixels, upper * 4) && isBackground(lower),
          "GetAovTexture() did not place the quad above the camera center");

  engine.SetEnablePresentation(true);
  for (int i = 0; i < 4; ++i) {
    const float black[] = {0, 0, 0, 0}, far = 1.0f;
    glClearNamedFramebufferfv(framebuffer, GL_COLOR, 0, black);
    glClearNamedFramebufferfv(framebuffer, GL_DEPTH, 0, &far);
    engine.Render(root, params);
  }
  GLint binding = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &binding);
  Require(GLuint(binding) == sentinelFramebuffer,
          "presentation changed the draw framebuffer");
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &binding);
  Require(GLuint(binding) == vao, "presentation changed the vertex array");
  glGetIntegerv(GL_ACTIVE_TEXTURE, &binding);
  Require(binding == GL_TEXTURE1, "presentation changed the active texture unit");
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
  Require(GLuint(binding) == textures[1], "presentation changed the GL texture binding");
  glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &binding);
  Require(GLuint(binding) == unpackBuffer,
          "presentation changed the pixel unpack buffer");
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &binding);
  Require(binding == width + 8, "presentation changed the pixel unpack stride");

  glGetTextureImage(textures[0], 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.size(),
                    pixels.data());
  Require(IsQuad(pixels, upper * 4) && isBackground(lower),
          "presentation did not place the quad above the camera center");
  std::vector<float> depth(width * height);
  glGetTextureImage(textures[1], 0, GL_DEPTH_COMPONENT, GL_FLOAT,
                    depth.size() * sizeof(float), depth.data());
  Require(depth[upper] > 0.0f && depth[upper] < 1.0f && depth[lower] == 1.0f,
          "presentation lost the foreground or background depth");

  for (const double y : {0.5, -0.5}) {
    const auto pick = camera.ComputeNarrowedFrustum({0, y}, {0.01, 0.01});
    UsdImagingGLEngine::IntersectionResultVector hits;
    const bool hit = engine.TestIntersection(
        {HdxPickTokens->resolveNearestToCenter}, pick.ComputeViewMatrix(),
        pick.ComputeProjectionMatrix(), root, params, &hits);
    Require(y > 0 ? hit && !hits.empty() &&
                        hits.front().hitPrimPath == SdfPath("/World/Quad")
                  : !hit,
            "pick result did not match the quad's viewport position");
  }

  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteFramebuffers(1, &sentinelFramebuffer);
  glDeleteVertexArrays(1, &vao);
  glDeleteTextures(2, textures);
  glDeleteBuffers(1, &unpackBuffer);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  Require(glGetError() == GL_NO_ERROR, "OpenGL error during presentation regression");
}

void VerifyRepeatedPresentation() {
  const SdfPath renderPath("/render"), inputPath("/input"), colorPath("/color");
  const SdfPath firstPresent("/firstPresent"), secondPresent("/secondPresent");
  const auto taskData = [](const auto& params) {
    using Params = std::decay_t<decltype(params)>;
    return HdRetainedContainerDataSource::New(
        HdLegacyTaskSchemaTokens->task,
        HdLegacyTaskSchema::Builder()
            .SetParameters(HdRetainedTypedSampledDataSource<Params>::New(params))
            .Build());
  };
  const auto scene = HdRetainedSceneIndex::New();
  HdxRenderTaskParams render;
  render.viewport = GfVec4f(0, 0, width, height);
  HdRenderPassAovBinding binding;
  binding.aovName = HdAovTokens->color;
  binding.renderBufferId = colorPath;
  binding.clearValue = VtValue(GfVec4f(0.25f, 0.5f, 0.75f, 1.0f));
  render.aovBindings = {binding};
  HdxAovInputTaskParams input;
  input.aovBufferPath = colorPath;

  std::array<GLuint, 2> destinations{}, textures{};
  glCreateFramebuffers(destinations.size(), destinations.data());
  glCreateTextures(GL_TEXTURE_2D, textures.size(), textures.data());
  for (size_t i = 0; i < destinations.size(); ++i) {
    glTextureStorage2D(textures[i], 1, GL_RGBA8, width, height);
    glNamedFramebufferTexture(destinations[i], GL_COLOR_ATTACHMENT0, textures[i], 0);
  }
  HdxPresentTaskParams present;
  present.enabled = true;
  present.dstApi = HgiTokens->OpenGL;
  present.dstRegion = GfVec4i(0, 0, width, height);
  present.dstFramebuffer = VtValue(uint32_t(destinations[0]));
  const auto first = taskData(present);
  present.dstFramebuffer = VtValue(uint32_t(destinations[1]));
  scene->AddPrims({{renderPath, HdPrimTypeTokens->task, taskData(render)},
                   {inputPath, HdPrimTypeTokens->task, taskData(input)},
                   {firstPresent, HdPrimTypeTokens->task, first},
                   {secondPresent, HdPrimTypeTokens->task, taskData(present)}});

  const auto plugin = HdRendererPluginRegistry::GetInstance().GetOrCreateRendererPlugin(
      TfToken("HdWolfiPlugin"));
  Require(bool(plugin), "could not load the WOLFI plugin for repeated presentation");
  const HdRendererCreateArgsSchema args(
      HdRendererCreateArgsSchema::Builder()
          .SetGpuEnabled(HdRetainedTypedSampledDataSource<bool>::New(true))
          .Build());
  const auto renderer = plugin->CreateRenderer(scene, args);
  Require(bool(renderer), "could not create a renderer for repeated presentation");
  auto* control = renderer->GetLegacyRenderControl();
  Require(control != nullptr, "missing native Hydra task control");
  control->Execute({renderPath, inputPath, firstPresent, secondPresent});

  const auto stats = control->GetRenderStats();
  Require(VtDictionaryGet<int64_t>(stats, "wolfiDeferredFrames") == 1,
          "presenting twice recorded another Vulkan frame");
  if (VtDictionaryGet<std::string>(stats, "wolfiPresentationMode") == "staging")
    Require(VtDictionaryGet<int64_t>(stats, "wolfiPresentationStaging") == 1,
            "presenting the same frame twice uploaded it twice");
  for (GLuint texture : textures) {
    std::array<unsigned char, 4> rgba{};
    glGetTextureSubImage(texture, 0, width / 2, height / 2, 0, 1, 1, 1, GL_RGBA,
                         GL_UNSIGNED_BYTE, rgba.size(), rgba.data());
    Require(std::abs(int(rgba[0]) - 64) <= 1 && std::abs(int(rgba[1]) - 128) <= 1 &&
                std::abs(int(rgba[2]) - 191) <= 1 && rgba[3] == 255,
            "repeated presentation lost the rendered frame");
  }
  glDeleteFramebuffers(destinations.size(), destinations.data());
  glDeleteTextures(textures.size(), textures.data());
  Require(glGetError() == GL_NO_ERROR, "OpenGL error during repeat presentation");
}
}  // namespace

int main(int argc, char** argv) {
  const std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr),
                                                                   XCloseDisplay);
  if (!display) {
    std::cout << "SKIP: GLX display is unavailable\n";
    return 77;
  }
  try {
    auto gl = std::make_unique<GLContext>(display.get());
    Require(gl->MakeCurrent(), "could not make a GLX context current");
    GarchGLApiLoad();
    PlugRegistry::GetInstance().RegisterPlugins(argc > 1 ? argv[1]
                                                         : HD_WOLFI_TEST_PLUGIN_ROOT);
    UsdImagingGLEngine::Parameters setup;
    setup.rendererPluginId = TfToken("HdWolfiPlugin");
    const auto yUpStage = UsdStage::Open(HD_WOLFI_TEST_SCENE);
    const auto zUpStage = UsdStage::Open(HD_WOLFI_TEST_Z_UP_SCENE);
    Require(yUpStage && zUpStage, "could not open the viewport fixtures");
    // UsdImagingGLEngine populates from the first stage it renders and
    // ignores the stage of later Render() roots, so each stage needs its own
    // engine. The Y-up engine is created in generation 0 and reused in
    // generation 2, so it must survive two GL context replacements.
    std::unique_ptr<UsdImagingGLEngine> yUpEngine, zUpEngine;
    for (int generation = 0; generation < 3; ++generation) {
      const auto& stage = generation == 1 ? zUpStage : yUpStage;
      auto& engine = generation == 1 ? zUpEngine : yUpEngine;
      if (!engine) {
        engine = std::make_unique<UsdImagingGLEngine>(setup);
        Require(engine->GetCurrentRendererId() == setup.rendererPluginId,
                "WOLFI did not load");
      }
      const auto upAxis = UsdGeomGetStageUpAxis(stage);
      const GfRotation rotation(GfVec3d::XAxis(), upAxis == UsdGeomTokens->z ? 90.0 : 0.0);
      GfFrustum camera;
      // Aim below the quad so an upside-down AOV cannot pass a center-pixel check.
      camera.SetPosition(rotation.TransformDir(GfVec3d(0, -0.75, 4)));
      camera.SetRotation(rotation);
      camera.SetPerspective(45.0, double(width) / height, 0.1, 20.0);
      std::cout << "Verifying " << upAxis << "-up stage in GL context generation "
                << generation << std::endl;
      VerifyContext(*engine, stage->GetPseudoRoot(), camera);
      if (generation < 2) {
        gl.reset();
        gl = std::make_unique<GLContext>(display.get());
        Require(gl->MakeCurrent(), "could not make the replacement GL context current");
      }
    }
    VerifyRepeatedPresentation();
    gl.reset();
    zUpEngine.reset();
    yUpEngine.reset();
    std::cout << "PASS: Y-up and Z-up AOV orientation, picking, GL state, depth, "
                 "context recreation and teardown, repeated presentation\n";
    return 0;
  } catch (const std::exception& failure) {
    std::cerr << failure.what() << '\n';
    return 1;
  }
}
