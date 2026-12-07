// M4 of materialx-implementation-plan.md: the renderer draws MaterialX
// materials with generated shaders.
// - Five quads under ambient-only white light: unlit red emission, two
//   standard_surface quads (green and red, one graph shape), open_pbr with a
//   blue image, and a material whose generation fails.
// - Before the shaders compile, every quad draws its SurfaceMaterial
//   constants (0.5 gray) with the default shader. After
//   WaitForMaterialShaders the generated shaders draw; the failed material
//   stays gray.
// - Stats: three pipelines for four MaterialX materials, one failure.
// - Shadows: a masked material (opacity 0) casts none; an opaque one of the
//   same shader still does.
// - Coat normal maps turn the coat highlight.
// - UDIM textures sample the tile under each texture coordinate.
// - UsdPreviewSurface's normal is in tangent space.
// - The SPIR-V cache serves new renderers; hot reload recompiles after an
//   engine shader edit and keeps working pipelines when the edit fails.
#include <MaterialXFormat/XmlIo.h>

#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <map>
#include <string_view>

#include "core/Texture.h"
#include "engine/Camera.h"
#include "engine/GLTFLoader.h"
#include "engine/Renderer.h"
#include "engine/material/MaterialSource.h"

using namespace whzengine;
namespace mx = MaterialX;

namespace {
int failures = 0;
void Fail(const std::string& message) {
  std::cerr << "FAIL: " << message << "\n";
  ++failures;
}

std::shared_ptr<const material::MaterialSource> Source(const std::string& body) {
  auto document = mx::createDocument();
  mx::readFromXmlString(document, "<?xml version=\"1.0\"?><materialx version=\"1.39\">" +
                                      body + "</materialx>");
  auto source = std::make_shared<material::MaterialSource>();
  source->document = document;
  return source;
}
std::string MaterialDocument(const std::string& shader) {
  return shader + R"(<surfacematerial name="M" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="S" /></surfacematerial>)";
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 4) {
    std::cerr << "usage: EngineMaterialXTest SHADERS MATERIALX_ROOT GLTF [--validate]\n";
    return 2;
  }
  bool validate = false;
  for (int i = 4; i < argc; ++i) validate |= std::string_view(argv[i]) == "--validate";
  auto context = std::make_shared<whzcore::Context>(
      nullptr,
      validate ? std::vector<std::string>{"VK_LAYER_KHRONOS_validation"}
               : std::vector<std::string>{},
      std::vector<std::string>{}, std::vector<std::string>{},
      VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
  auto queue = context->createGraphicsCommandQueue(1, 1);
  auto submit = [&](const std::function<void(VkCommandBuffer)>& record) {
    auto cmd = queue.getCmdBufferToBegin();
    record(cmd);
    queue.endCmdBuffer(cmd);
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    info.commandBufferCount = 1;
    info.pCommandBuffers = &cmd;
    queue.submit(&info);
    queue.waitForCompletion();
  };
  RendererCreateInfo info{context, argv[1], 2, submit};
  info.materialLibrary = argv[2];
  info.materialShaderThreads = 2;
  // A fresh SPIR-V cache for this run.
  const auto spirvCache = std::filesystem::temp_directory_path() /
                          ("wolfi-spirv-test-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::remove_all(spirvCache);
  info.shaderCacheDirectory = spirvCache.string();
  auto renderer = std::make_unique<Renderer>(info);

  // Columns of the 40 x 16 output, 8 pixels each.
  constexpr int kColumns = 5, kWidth = 8 * kColumns, kHeight = 16;
  const std::array<std::string, kColumns> materials{"unlit", "green", "red", "image",
                                                    "broken"};
  RenderScene scene;
  scene.sceneVersion = scene.meshVersion = scene.materialVersion = scene.lightingVersion = 1;
  for (int column = 0; column < kColumns; ++column) {
    const float center = -1 + .4f * column + .2f;
    std::vector<Vertex> vertices;
    for (const glm::vec2 corner : std::array<glm::vec2, 4>{
             {{-.15f, -.8f}, {.15f, -.8f}, {.15f, .8f}, {-.15f, .8f}}}) {
      Vertex vertex{};
      vertex.position = glm::vec3(center + corner.x, corner.y, .5f);
      vertex.normal = glm::vec3(0, 0, 1);
      vertex.texCoord = glm::vec2(corner.x > 0, corner.y > 0);
      vertices.push_back(vertex);
    }
    RenderMesh mesh;
    mesh.geometry = MakeRenderGeometry(std::move(vertices), {0, 1, 2, 0, 2, 3});
    mesh.revision = 1;
    mesh.primId = column + 1;
    mesh.material = materials[column];
    scene.meshes.emplace(std::to_string(column), std::move(mesh));
  }
  auto add = [&](const std::string& name, const std::string& document) {
    SurfaceMaterial material;
    material.supported = true;
    material.revision = 1;
    material.diffuse = glm::vec3(.5f);  // The stand-in until the shader compiles
    material.mtlx = Source(document);
    scene.materials[name] = material;
  };
  add("unlit", MaterialDocument(R"(<surface_unlit name="S" type="surfaceshader">
      <input name="emission" type="float" value="1" />
      <input name="emission_color" type="color3" value="1, 0, 0" /></surface_unlit>)"));
  auto standard = [](const char* color) {
    return MaterialDocument(std::string(R"(<standard_surface name="S" type="surfaceshader">
      <input name="base" type="float" value="1" />
      <input name="specular" type="float" value="0" />
      <input name="base_color" type="color3" value=")") +
                    color + R"(" /></standard_surface>)");
  };
  add("green", standard("0, 1, 0"));
  add("red", standard("1, 0, 0"));
  add("image", MaterialDocument(R"(<image name="I" type="color3">
      <input name="file" type="filename" value="blue.png" /></image>
    <open_pbr_surface name="S" type="surfaceshader">
      <input name="base_color" type="color3" nodename="I" />
      <input name="specular_weight" type="float" value="0" /></open_pbr_surface>)"));
  // measured_edf has no genwolfi implementation.
  add("broken", MaterialDocument(R"(<measured_edf name="E" type="EDF" />
    <surface name="S" type="surfaceshader">
      <input name="edf" type="EDF" nodename="E" /></surface>)"));

  RenderLight light;
  light.type = RenderLight::Spot;
  light.transform = glm::translate(glm::mat4(1), glm::vec3(0, 0, 2));
  light.color = glm::vec3(0);
  light.ambientColor = glm::vec3(1);
  scene.lights["ambient"] = light;

  ImageProvider images;
  int decodes = 0;
  images.decode = [&](const TextureBinding& binding, int) {
    ++decodes;
    if (binding.file != "blue.png" || binding.srgb)
      Fail("unexpected texture " + binding.file + (binding.srgb ? " (sRGB)" : ""));
    DecodedImage image;
    image.bytes = {0, 0, 255, 255};
    return image;
  };
  renderer->Sync(scene, images);

  FrameRequest frame;
  frame.camera = {0, 0, 2};
  frame.view = glm::lookAtRH(frame.camera, glm::vec3(0, 0, .5f), glm::vec3(0, 1, 0));
  frame.projection = OrthographicProjection(-1, 1, -1, 1, .1, 10);
  frame.clearColor = {0, 0, 0, 1};
  frame.enableSSAO = false;
  for (int i = 0; i < kColumns; ++i) frame.visibleMeshes.insert(std::to_string(i));
  std::array<std::shared_ptr<whzcore::Texture>, 4> textures;
  const std::array<VkFormat, 4> formats{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT,
                                        VK_FORMAT_R32_SINT, VK_FORMAT_R32_SINT};
  for (int i = 0; i < 4; ++i) {
    textures[i] = context->createTexture(
        VK_IMAGE_TYPE_2D, formats[i], 0,
        (i == 1 ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {kWidth, kHeight, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    frame.outputs[i] = {textures[i]->vkImage(), textures[i]->vkImageView(), formats[i],
                        {kWidth, kHeight}, VK_IMAGE_LAYOUT_UNDEFINED};
  }
  auto pixels =
      context->createReadbackBuffer(kWidth * kHeight * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  auto render = [&] {
    std::shared_ptr<void> lifetime;
    submit([&](VkCommandBuffer cmd) {
      for (int i = 0; i < 4; ++i) {
        auto next = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                           : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        TransitionExternalImage(*context, cmd, frame.outputs[i], next);
        frame.outputs[i].layout = next;
      }
      lifetime = renderer->Record(cmd, frame, 0).lifetime;
      TransitionExternalImage(*context, cmd, frame.outputs[0],
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      frame.outputs[0].layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {kWidth, kHeight, 1};
      context->vk().vkCmdCopyImageToBuffer(cmd, frame.outputs[0].image,
                                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                           pixels->vkBuffer(), 1, &copy);
    });
    pixels->invalidate();
  };
  auto check = [&](const char* when, int column, glm::ivec3 expected) {
    const auto* p = static_cast<const unsigned char*>(pixels->map()) +
                    ((kHeight / 2) * kWidth + column * 8 + 4) * 4;
    const glm::ivec3 actual(p[0], p[1], p[2]);
    if (glm::any(glm::greaterThan(glm::abs(actual - expected), glm::ivec3(3))))
      Fail(std::string(when) + ": " + materials[column] + " is " + std::to_string(actual.r) +
           "," + std::to_string(actual.g) + "," + std::to_string(actual.b) + ", expected " +
           std::to_string(expected.r) + "," + std::to_string(expected.g) + "," +
           std::to_string(expected.b));
  };
  auto stat = [&](const char* name) {
    const auto stats = renderer->GetStats();
    const auto it = stats.find(name);
    return it == stats.end() ? 0. : it->second;
  };

  // First frame: the default shader draws the header constants, unless a
  // compile already finished (Record publishes those).
  render();
  if (stat("materialPipelines") == 0) {
    for (int column = 0; column < kColumns; ++column) check("stand-in", column, {128, 128, 128});
    std::cout << "first frame drew every material with the default shader\n";
  } else {
    std::cout << "a compile finished before the first frame; stand-in check skipped\n";
  }

  renderer->WaitForMaterialShaders();
  render();
  check("compiled", 0, {255, 0, 0});
  check("compiled", 1, {0, 255, 0});
  check("compiled", 2, {255, 0, 0});
  check("compiled", 3, {0, 0, 255});
  check("compiled", 4, {128, 128, 128});
  if (stat("materialInstances") != 4 || stat("materialGenerateFailures") != 1 ||
      stat("materialPipelines") != 3 || stat("materialShadersFailed") != 0 ||
      stat("materialShadersPending") != 0 || decodes != 1)
    Fail("stats: " + std::to_string(stat("materialInstances")) + " instances, " +
         std::to_string(stat("materialGenerateFailures")) + " generation failures, " +
         std::to_string(stat("materialPipelines")) + " pipelines, " +
         std::to_string(stat("materialShadersFailed")) + " failed, " +
         std::to_string(decodes) + " decodes");

  // A value edit keeps the shader: no new pipeline, new color.
  scene.materials["red"].mtlx = Source(standard("1, 1, 0"));
  scene.materials["red"].revision = 2;
  ++scene.materialVersion;
  renderer->Sync(scene, images);
  renderer->WaitForMaterialShaders();
  render();
  check("re-valued", 2, {255, 255, 0});
  if (stat("materialPipelines") != 3 || stat("materialGenerations") != 5)
    Fail("a value edit should regenerate one material and compile nothing");

  // Removing the last user of a shape releases its pipeline.
  scene.meshes.erase("3");
  frame.visibleMeshes.erase("3");
  ++scene.meshVersion;
  renderer->Sync(scene, images);
  render();
  if (stat("materialPipelines") != 2 || stat("materialInstances") != 3)
    Fail("removing the image material should release its pipeline and instance");

  // The SPIR-V cache (M6): the first renderer wrote its three shaders. A new
  // renderer serves the scene's two shapes from it and draws the same; after
  // truncating every file, the next one compiles and rewrites them.
  if (stat("materialSpirvCacheWrites") != 3 || stat("materialSpirvCacheHits") != 0)
    Fail("the first renderer should write three SPIR-V cache files");
  for (const bool corrupt : {false, true}) {
    if (corrupt)
      for (const auto& entry : std::filesystem::directory_iterator(spirvCache))
        std::filesystem::resize_file(entry.path(), 10);
    renderer = std::make_unique<Renderer>(info);
    renderer->Sync(scene, images);
    renderer->WaitForMaterialShaders();
    render();
    check(corrupt ? "recompiled" : "cached", 0, {255, 0, 0});
    check(corrupt ? "recompiled" : "cached", 2, {255, 255, 0});
    const double hits = stat("materialSpirvCacheHits"), writes = stat("materialSpirvCacheWrites");
    std::cout << (corrupt ? "after truncating the cache: " : "from the cache: ") << hits
              << " hits, " << writes << " writes, " << stat("materialShaderCompileMs")
              << " ms\n";
    if (corrupt ? hits != 0 || writes != 2 : hits != 2 || writes != 0)
      Fail(corrupt ? "truncated cache files should be recompiled and rewritten"
                   : "a new renderer should compile nothing it has cached");
  }

  // Hot reload (M6): a renderer watching a copy of the shader directory. An
  // edit that swaps emission's red and blue in the G-buffer turns the unlit
  // red quad blue once Sync notices it; a later edit that does not compile
  // keeps the blue pipelines.
  {
    const auto shaders = std::filesystem::temp_directory_path() /
                         (spirvCache.filename().string() + "-shaders");
    std::filesystem::remove_all(shaders);
    std::filesystem::copy(argv[1], shaders, std::filesystem::copy_options::recursive);
    RendererCreateInfo watching = info;
    watching.shaderDirectory = shaders.string();
    watching.watchShaderSources = true;
    renderer = std::make_unique<Renderer>(watching);
    renderer->Sync(scene, images);
    renderer->WaitForMaterialShaders();
    render();
    check("before reload", 0, {255, 0, 0});
    auto edit = [&](const std::string& from, const std::string& to) {
      const auto file = shaders / "gbuffer_material.slang";
      std::ifstream in(file);
      std::string text{std::istreambuf_iterator<char>(in), {}};
      const auto at = text.find(from);
      if (at == std::string::npos) {
        Fail("gbuffer_material.slang has no '" + from + "' to edit");
        return;
      }
      text.replace(at, from.size(), to);
      std::ofstream(file, std::ios::trunc) << text;
      // The watch checks at most twice a second.
      std::this_thread::sleep_for(std::chrono::milliseconds(600));
      renderer->Sync(scene, images);
      renderer->WaitForMaterialShaders();
      render();
    };
    const std::string pack = "  const GBufferTargets packed = packGBuffer(s);";
    edit(pack, "  s.emission = s.emission.bgr;\n" + pack);
    check("reloaded", 0, {0, 0, 255});
    check("reloaded", 1, {0, 255, 0});
    if (stat("materialShaderReloads") != 1 || stat("materialShaderReloadFailures") != 0)
      Fail("one reload, without failures, expected");
    edit(pack, pack + "\n  this does not compile;");
    check("failed reload", 0, {0, 0, 255});
    if (stat("materialShaderReloads") != 2 || stat("materialShaderReloadFailures") != 2)
      Fail("a reload that does not compile should keep both shaders' pipelines");
    std::cout << "hot reload: " << stat("materialShaderReloads") << " reloads, "
              << stat("materialShaderReloadFailures") << " failed recompiles kept\n";
    renderer.reset();
    std::filesystem::remove_all(shaders);
  }

  // glTF: the loader's gltf_pbr document. The quad is black with no
  // specular and an sRGB emissive texture (0, 128, 255), which the shader
  // decodes: 128 is 0.2158 linear (55). The stand-in is the header's white
  // emission.
  {
    auto gltf = GLTFLoader().loadForRendering(argv[3]);
    if (!gltf) {
      Fail("cannot load " + std::string(argv[3]));
    } else {
      renderer = std::make_unique<Renderer>(info);
      if (!gltf->scene.materials.at("0").mtlx) Fail("glTF material without a MaterialX document");
      renderer->Sync(gltf->scene, gltf->images);
      frame.visibleMeshes.clear();
      for (const auto& [key, mesh] : gltf->scene.meshes) frame.visibleMeshes.insert(key);
      render();
      if (stat("materialPipelines") == 0) check("glTF stand-in", 2, {255, 255, 255});
      renderer->WaitForMaterialShaders();
      render();
      check("glTF", 2, {0, 55, 255});
      if (stat("materialPipelines") != 1 || stat("materialGenerateFailures") != 0)
        Fail("the glTF material should compile one shader");
    }
  }

  // Shadows of masked materials (M6). A spot light above a white ground, and
  // two occluders of one graph shape, so one shader and one bin: opacity 1 on
  // the left, 0 on the right. The masked bin draws its shadows with the
  // material's fragmentShadow, and the record flags keep the opaque occluder
  // (and the ground) opaque in it. Seen from above, the cutout is invisible,
  // and the ground below it must stay lit.
  {
    renderer = std::make_unique<Renderer>(info);
    RenderScene shadows;
    shadows.sceneVersion = shadows.meshVersion = shadows.materialVersion =
        shadows.lightingVersion = 1;
    auto quad = [&](const std::string& name, glm::vec2 low, glm::vec2 high, float z,
                    const std::string& material) {
      std::vector<Vertex> vertices;
      for (const glm::vec2 corner :
           std::array<glm::vec2, 4>{{{low.x, low.y}, {high.x, low.y}, {high.x, high.y},
                                     {low.x, high.y}}}) {
        Vertex vertex{};
        vertex.position = glm::vec3(corner, z);
        vertex.normal = glm::vec3(0, 0, 1);
        vertex.texCoord = (corner - low) / (high - low);
        vertices.push_back(vertex);
      }
      RenderMesh mesh;
      mesh.geometry = MakeRenderGeometry(std::move(vertices), {0, 1, 2, 0, 2, 3});
      mesh.revision = 1;
      mesh.material = material;
      shadows.meshes.emplace(name, std::move(mesh));
    };
    auto surface = [&](const std::string& name, const char* opacity) {
      SurfaceMaterial material;
      material.supported = true;
      material.revision = 1;
      material.mtlx = Source(MaterialDocument(std::string(R"(
        <standard_surface name="S" type="surfaceshader">
          <input name="base" type="float" value="1" />
          <input name="specular" type="float" value="0" />
          <input name="base_color" type="color3" value="1, 1, 1" />
          <input name="opacity" type="color3" value=")") +
                                              opacity + R"(" /></standard_surface>)"));
      shadows.materials[name] = material;
    };
    surface("ground", "1, 1, 1");
    surface("opaque", "1, 1, 1");
    surface("cutout", "0, 0, 0");
    quad("ground", {-1, -1}, {1, 1}, 0, "ground");
    quad("opaque", {-.6f, -.3f}, {-.2f, .3f}, .5f, "opaque");
    quad("cutout", {.2f, -.3f}, {.6f, .3f}, .5f, "cutout");
    RenderLight spot;
    spot.type = RenderLight::Spot;
    spot.transform = glm::translate(glm::mat4(1), glm::vec3(0, 0, 2));
    spot.color = glm::vec3(4);
    spot.ambientColor = glm::vec3(0);
    shadows.lights["spot"] = spot;
    renderer->Sync(shadows, images);
    renderer->WaitForMaterialShaders();
    frame.visibleMeshes = {"ground", "opaque", "cutout"};
    frame.enableShadows = true;
    frame.enableCameraLight = false;
    frame.lightDistanceScale = 1;  // Scene units are meters
    frame.camera = {0, 0, 3};
    frame.view = glm::lookAtRH(frame.camera, glm::vec3(0), glm::vec3(0, 1, 0));
    render();
    // Ground pixel at x (the camera sees [-1, 1] across kWidth), mid-height.
    auto green = [&](float x) {
      const int column = std::clamp(int((x + 1) / 2 * kWidth), 0, kWidth - 1);
      const auto* p = static_cast<const unsigned char*>(pixels->map()) +
                      ((kHeight / 2) * kWidth + column) * 4;
      return int(p[1]);
    };
    // The occluders' shadows reach x = ±(0.27 .. 0.8) on the ground; the
    // opaque occluder itself hides x up to -0.2.
    const int lit = green(0), shadowed = green(-.75f), cutout = green(.75f),
              below = green(.4f);
    std::cout << "shadows: lit " << lit << ", under the opaque occluder " << shadowed
              << ", under the cutout " << cutout << " and " << below << "\n";
    if (stat("materialPipelines") != 1) Fail("the three surfaces should share one shader");
    if (lit < 60 || shadowed > lit / 4)
      Fail("the opaque occluder of a masked bin should cast its shadow");
    if (cutout < lit * 6 / 10 || below < lit * 6 / 10)
      Fail("a cutout (opacity 0) should cast no shadow");
  }

  // Coat normal maps (M6): black, non-specular quads with a smooth coat whose
  // normal comes from a normal map, lit and seen from straight above. A flat
  // map mirrors the light into the camera; a map tilted 45 degrees about the
  // tangent's normal turns the coat highlight away. One graph shape, so the
  // textures alone differ.
  {
    renderer = std::make_unique<Renderer>(info);
    RenderScene coats;
    coats.sceneVersion = coats.meshVersion = coats.materialVersion = coats.lightingVersion = 1;
    for (const auto& [name, x] : {std::pair{"flat", -.3f}, std::pair{"tilted", .3f}}) {
      std::vector<Vertex> vertices;
      for (const glm::vec2 corner : std::array<glm::vec2, 4>{
               {{-.15f, -.4f}, {.15f, -.4f}, {.15f, .4f}, {-.15f, .4f}}}) {
        Vertex vertex{};
        vertex.position = glm::vec3(x + corner.x, corner.y, 0);
        vertex.normal = glm::vec3(0, 0, 1);
        vertex.tangent = glm::vec4(1, 0, 0, 1);
        vertex.texCoord = glm::vec2(corner.x > 0, corner.y > 0);
        vertices.push_back(vertex);
      }
      RenderMesh mesh;
      mesh.geometry = MakeRenderGeometry(std::move(vertices), {0, 1, 2, 0, 2, 3});
      mesh.revision = 1;
      mesh.material = name;
      coats.meshes.emplace(name, std::move(mesh));
      SurfaceMaterial material;
      material.supported = true;
      material.revision = 1;
      material.mtlx = Source(MaterialDocument(std::string(R"(
        <image name="I" type="vector3"><input name="file" type="filename" value=")") +
                                              name + R"(.png" /></image>
        <normalmap name="N" type="vector3"><input name="in" type="vector3" nodename="I" />
        </normalmap>
        <standard_surface name="S" type="surfaceshader">
          <input name="base_color" type="color3" value="0, 0, 0" />
          <input name="specular" type="float" value="0" />
          <input name="coat" type="float" value="1" />
          <input name="coat_roughness" type="float" value="0.15" />
          <input name="coat_normal" type="vector3" nodename="N" /></standard_surface>)"));
      coats.materials[name] = material;
    }
    RenderLight spot;
    spot.type = RenderLight::Spot;
    // Far above, so light and view are nearly vertical over both quads.
    spot.transform = glm::translate(glm::mat4(1), glm::vec3(0, 0, 100));
    spot.color = glm::vec3(2e4f);
    spot.ambientColor = glm::vec3(0);
    coats.lights["spot"] = spot;
    ImageProvider normals;
    normals.decode = [&](const TextureBinding& binding, int) {
      DecodedImage image;
      // Tangent-space normals: (0, 0, 1), and 45 degrees toward the tangent.
      image.bytes = binding.file == "flat.png" ? std::vector<uint8_t>{128, 128, 255, 255}
                                               : std::vector<uint8_t>{218, 128, 218, 255};
      return image;
    };
    renderer->Sync(coats, normals);
    renderer->WaitForMaterialShaders();
    frame.visibleMeshes = {"flat", "tilted"};
    frame.enableShadows = false;
    frame.camera = {0, 0, 100};
    frame.view = glm::lookAtRH(frame.camera, glm::vec3(0), glm::vec3(0, 1, 0));
    frame.projection = OrthographicProjection(-1, 1, -1, 1, 1, 200);
    render();
    auto luminance = [&](float x) {
      const int column = std::clamp(int((x + 1) / 2 * kWidth), 0, kWidth - 1);
      const auto* p = static_cast<const unsigned char*>(pixels->map()) +
                      ((kHeight / 2) * kWidth + column) * 4;
      return int(p[0]) + p[1] + p[2];
    };
    const int flat = luminance(-.3f), tilted = luminance(.3f);
    std::cout << "coat normal maps: flat " << flat << ", tilted " << tilted << "\n";
    if (stat("materialPipelines") != 1) Fail("both coats should share one shader");
    if (flat < 150 || tilted * 4 > flat)
      Fail("the coat highlight should follow the coat normal map");
  }

  // UsdPreviewSurface's normal input is a tangent-space normal, (0, 0, 1)
  // by default. Two quads facing +Y, seen and lit from +Y: the default
  // normal must follow the geometry (lit), and a normal tilted 45 degrees
  // toward the tangent must dim the light. Read as world space, both would
  // face +Z and stay black.
  {
    renderer = std::make_unique<Renderer>(info);
    RenderScene walls;
    walls.sceneVersion = walls.meshVersion = walls.materialVersion = walls.lightingVersion = 1;
    for (const auto& [name, x] : {std::pair{"default", -.4f}, std::pair{"tilted", .4f}}) {
      std::vector<Vertex> vertices;
      for (const glm::vec2 corner : std::array<glm::vec2, 4>{
               {{-.25f, -.5f}, {.25f, -.5f}, {.25f, .5f}, {-.25f, .5f}}}) {
        Vertex vertex{};
        vertex.position = glm::vec3(x + corner.x, 0, corner.y);
        vertex.normal = glm::vec3(0, 1, 0);
        vertex.tangent = glm::vec4(1, 0, 0, 1);
        vertex.texCoord = glm::vec2(corner.x > 0, corner.y > 0);
        vertices.push_back(vertex);
      }
      RenderMesh mesh;
      mesh.geometry = MakeRenderGeometry(std::move(vertices), {0, 1, 2, 0, 2, 3});
      mesh.revision = 1;
      mesh.material = name;
      walls.meshes.emplace(name, std::move(mesh));
      SurfaceMaterial material;
      material.supported = true;
      material.revision = 1;
      material.mtlx = Source(MaterialDocument(
          std::string(R"(<UsdPreviewSurface name="S" type="surfaceshader">
          <input name="diffuseColor" type="color3" value="0, 0.5, 0" />
          <input name="roughness" type="float" value="1" />)") +
          (std::string_view(name) == "tilted"
               ? R"(<input name="normal" type="vector3" value="0.7071, 0, 0.7071" />)"
               : "") +
          "</UsdPreviewSurface>"));
      walls.materials[name] = material;
    }
    RenderLight spot;
    spot.type = RenderLight::Spot;
    spot.transform = glm::inverse(
        glm::lookAtRH(glm::vec3(0, 50, 0), glm::vec3(0), glm::vec3(0, 0, 1)));
    spot.color = glm::vec3(5000);
    spot.ambientColor = glm::vec3(0);
    walls.lights["spot"] = spot;
    renderer->Sync(walls, images);
    renderer->WaitForMaterialShaders();
    frame.visibleMeshes = {"default", "tilted"};
    frame.enableShadows = false;
    frame.camera = {0, 3, 0};
    frame.view = glm::lookAtRH(frame.camera, glm::vec3(0), glm::vec3(0, 0, 1));
    frame.projection = OrthographicProjection(-1, 1, -1, 1, .5, 10);
    render();
    auto green = [&](float x) {
      const int column = std::clamp(int((x + 1) / 2 * kWidth), 0, kWidth - 1);
      return int(static_cast<const unsigned char*>(pixels->map())[((kHeight / 2) * kWidth +
                                                                   column) * 4 + 1]);
    };
    // Looking along -Y with +Z up, world +X is on the image's left.
    const int flat = green(.4f), tilted = green(-.4f);
    std::cout << "UsdPreviewSurface tangent-space normal: default " << flat << ", tilted "
              << tilted << "\n";
    if (flat < 50) Fail("UsdPreviewSurface's default normal should follow the geometry");
    if (tilted > flat * 85 / 100 || tilted < flat / 2)
      Fail("UsdPreviewSurface's normal should be tilted in tangent space");
  }

  // UDIM (M6): an unlit quad whose texture coordinates span tiles 1001,
  // 1002, 1011 and 1012. The first three tiles exist (red, green, blue); the
  // missing one reads as black.
  {
    const auto tiles = std::filesystem::temp_directory_path() /
                       ("wolfi-udim-test-" +
                        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(tiles);
    const std::map<std::string, std::vector<uint8_t>> colors{
        {"1001", {255, 0, 0, 255}}, {"1002", {0, 255, 0, 255}}, {"1011", {0, 0, 255, 255}}};
    for (const auto& [tile, color] : colors)
      std::ofstream(tiles / ("tile." + tile + ".png")) << "stand-in";  // Decoded below
    renderer = std::make_unique<Renderer>(info);
    RenderScene udim;
    udim.sceneVersion = udim.meshVersion = udim.materialVersion = udim.lightingVersion = 1;
    std::vector<Vertex> vertices;
    for (const glm::vec2 st : std::array<glm::vec2, 4>{{{0, 0}, {2, 0}, {2, 2}, {0, 2}}}) {
      Vertex vertex{};
      vertex.position = glm::vec3(st * .8f - .8f, 0);
      vertex.normal = glm::vec3(0, 0, 1);
      vertex.tangent = glm::vec4(1, 0, 0, 1);
      vertex.texCoord = glm::vec2(st.x, 1 - st.y);  // Engine convention: origin top left
      vertices.push_back(vertex);
    }
    RenderMesh mesh;
    mesh.geometry = MakeRenderGeometry(std::move(vertices), {0, 1, 2, 0, 2, 3});
    mesh.revision = 1;
    mesh.material = "udim";
    udim.meshes.emplace("udim", std::move(mesh));
    SurfaceMaterial material;
    material.supported = true;
    material.revision = 1;
    material.mtlx = Source(MaterialDocument(R"(
        <image name="I" type="color3"><input name="file" type="filename" value=")" +
                                            (tiles / "tile.<UDIM>.png").string() + R"(" />
        </image>
        <surface_unlit name="S" type="surfaceshader">
          <input name="emission_color" type="color3" nodename="I" /></surface_unlit>)"));
    udim.materials["udim"] = material;
    ImageProvider provider;
    provider.decode = [&](const TextureBinding& binding, int) {
      DecodedImage image;
      for (const auto& [tile, color] : colors)
        if (binding.file.find("tile." + tile + ".") != std::string::npos) image.bytes = color;
      if (image.bytes.empty()) Fail("unexpected UDIM tile " + binding.file);
      return image;
    };
    renderer->Sync(udim, provider);
    renderer->WaitForMaterialShaders();
    frame.visibleMeshes = {"udim"};
    frame.enableShadows = false;
    frame.camera = {0, 0, 10};
    frame.view = glm::lookAtRH(frame.camera, glm::vec3(0), glm::vec3(0, 1, 0));
    frame.projection = OrthographicProjection(-1, 1, -1, 1, 1, 20);
    render();
    auto color = [&](float x, float y) {
      const int column = std::clamp(int((x + 1) / 2 * kWidth), 0, kWidth - 1);
      const int row = std::clamp(int((1 - y) / 2 * kHeight), 0, kHeight - 1);
      const auto* p =
          static_cast<const unsigned char*>(pixels->map()) + (row * kWidth + column) * 4;
      return glm::ivec3(p[0], p[1], p[2]);
    };
    auto dominant = [](glm::ivec3 c, int channel) {
      return c[channel] > 60 && c[channel] > 3 * c[(channel + 1) % 3] &&
             c[channel] > 3 * c[(channel + 2) % 3];
    };
    const auto t1001 = color(-.4f, -.4f), t1002 = color(.4f, -.4f), t1011 = color(-.4f, .4f),
               t1012 = color(.4f, .4f);
    std::cout << "UDIM: 1001 " << t1001.r << "," << t1001.g << "," << t1001.b << "; 1002 "
              << t1002.r << "," << t1002.g << "," << t1002.b << "; 1011 " << t1011.r << ","
              << t1011.g << "," << t1011.b << "; 1012 (missing) " << t1012.r << ","
              << t1012.g << "," << t1012.b << "\n";
    if (stat("materialUdimTextures") < 1) Fail("the material should have a UDIM texture");
    if (stat("materialPipelines") != 1) Fail("the UDIM material should get its shader");
    if (!dominant(t1001, 0) || !dominant(t1002, 1) || !dominant(t1011, 2))
      Fail("each UDIM tile should show its own image");
    if (t1012.r + t1012.g + t1012.b > 30) Fail("a missing UDIM tile should read as black");
    std::filesystem::remove_all(tiles);
  }

  // Transmission: transmissive materials are drawn after opaque lighting and
  // refract the lit opaque scene. No dome and no lights: what a glass quad
  // shows is only the unlit ground behind it, which the dome-only
  // transmission rendered black.
  {
    renderer = std::make_unique<Renderer>(info);
    RenderScene glass;
    glass.sceneVersion = glass.meshVersion = glass.materialVersion = glass.lightingVersion = 1;
    // A quad of half size `half` around center, turned by angle (radians)
    // about the Y axis; its normal faces +Z before the turn, -Z when flipped.
    auto quad = [&](const std::string& name, glm::vec3 center, glm::vec2 half, float angle,
                    bool flip, const std::string& material) {
      const glm::mat3 turn = glm::mat3(glm::rotate(glm::mat4(1), angle, glm::vec3(0, 1, 0)));
      std::vector<Vertex> vertices;
      for (const glm::vec2 corner : std::array<glm::vec2, 4>{
               {{-half.x, -half.y}, {half.x, -half.y}, {half.x, half.y}, {-half.x, half.y}}}) {
        Vertex vertex{};
        vertex.position = center + turn * glm::vec3(corner, 0);
        vertex.normal = turn * glm::vec3(0, 0, flip ? -1 : 1);
        vertex.texCoord = glm::vec2(corner.x > 0, corner.y > 0);
        vertices.push_back(vertex);
      }
      RenderMesh mesh;
      mesh.geometry = MakeRenderGeometry(std::move(vertices), {0, 1, 2, 0, 2, 3});
      mesh.revision = 1;
      mesh.material = material;
      glass.meshes.insert_or_assign(name, std::move(mesh));
    };
    auto setMaterial = [&](const std::string& name, const std::string& shader) {
      SurfaceMaterial material;
      material.supported = true;
      material.revision = glass.materials.contains(name) ? glass.materials[name].revision + 1 : 1;
      material.mtlx = Source(MaterialDocument(shader));
      glass.materials[name] = material;
    };
    auto unlit = [](const char* color) {
      return std::string(R"(<surface_unlit name="S" type="surfaceshader">
        <input name="emission" type="float" value="1" />
        <input name="emission_color" type="color3" value=")") +
             color + R"(" /></surface_unlit>)";
    };
    auto glassShader = [](const char* color, const char* ior, bool thin) {
      return std::string(R"(<standard_surface name="S" type="surfaceshader">
        <input name="base" type="float" value="0" />
        <input name="specular_roughness" type="float" value="0" />
        <input name="transmission" type="float" value="1" />
        <input name="transmission_color" type="color3" value=")") +
             color + R"(" /><input name="specular_IOR" type="float" value=")" + ior +
             R"(" /><input name="thin_walled" type="boolean" value=")" +
             (thin ? "true" : "false") + R"(" /></standard_surface>)";
    };
    setMaterial("red", unlit("1, 0, 0"));
    setMaterial("green", unlit("0, 1, 0"));
    setMaterial("clear", glassShader("1, 1, 1", "1.5", true));
    setMaterial("tinted", glassShader("0, 1, 0", "1.5", true));
    quad("ground", {0, 0, 0}, {1, 1}, 0, false, "red");
    quad("clear", {-.5f, 0, .5f}, {.35f, .9f}, 0, false, "clear");
    quad("tinted", {.5f, 0, .5f}, {.35f, .9f}, 0, false, "tinted");
    renderer->Sync(glass, images);
    renderer->WaitForMaterialShaders();
    frame.visibleMeshes = {"ground", "clear", "tinted"};
    frame.enableShadows = false;
    frame.enableCameraLight = false;
    frame.camera = {0, 0, 3};
    frame.view = glm::lookAtRH(frame.camera, glm::vec3(0), glm::vec3(0, 1, 0));
    frame.projection = OrthographicProjection(-1, 1, -1, 1, .5, 10);
    render();
    auto color = [&](float x) {
      const int column = std::clamp(int((x + 1) / 2 * kWidth), 0, kWidth - 1);
      const auto* p = static_cast<const unsigned char*>(pixels->map()) +
                      ((kHeight / 2) * kWidth + column) * 4;
      return glm::ivec3(p[0], p[1], p[2]);
    };
    const glm::ivec3 bare = color(0), clear = color(-.5f), tinted = color(.5f);
    std::cout << "transmission: ground " << bare.r << ", through clear glass " << clear.r
              << "," << clear.g << "," << clear.b << ", through green glass " << tinted.r
              << "," << tinted.g << "," << tinted.b << "\n";
    if (bare.r < 200) Fail("the unlit red ground should be red");
    if (clear.r < bare.r * 85 / 100 || clear.g > 20 || clear.b > 20)
      Fail("clear glass should show the red ground behind it");
    if (tinted.r > 30) Fail("green glass should block the red ground behind it");

    // Refraction: a solid slab (front and back faces 0.2 apart) turned 40
    // degrees over a ground split into red (x < 0) and green halves. With IOR
    // 1 the boundary is seen where it is; with IOR 1.5 the refracted ray
    // lands elsewhere, so some pixels across the boundary change color.
    quad("ground", {-.5f, 0, 0}, {.5f, 1}, 0, false, "red");
    quad("right", {.5f, 0, 0}, {.5f, 1}, 0, false, "green");
    const float angle = glm::radians(40.f);
    const glm::vec3 normal(std::sin(angle), 0, std::cos(angle));
    quad("front", glm::vec3(0, 0, .5f) + .1f * normal, {.5f, .9f}, angle, false, "slab");
    quad("back", glm::vec3(0, 0, .5f) - .1f * normal, {.5f, .9f}, angle, true, "slab");
    glass.meshes.erase("clear");
    glass.meshes.erase("tinted");
    auto row = [&](const char* ior) {
      setMaterial("slab", glassShader("1, 1, 1", ior, false));
      ++glass.meshVersion;
      ++glass.materialVersion;
      renderer->Sync(glass, images);
      renderer->WaitForMaterialShaders();
      frame.visibleMeshes = {"ground", "right", "front", "back"};
      render();
      std::vector<int> greener;  // Per column: green dominates red
      for (int column = 0; column < kWidth; ++column) {
        const glm::ivec3 c = color((column + .5f) / kWidth * 2 - 1);
        greener.push_back(c.g > c.r);
      }
      return greener;
    };
    const auto straight = row("1.0"), refracted = row("1.5");
    int changed = 0;
    for (int column = 0; column < kWidth; ++column) changed += straight[column] != refracted[column];
    std::cout << "refraction: " << changed << " columns change color through a 40-degree slab\n";
    if (changed < 1) Fail("a solid slab of IOR 1.5 should displace what it shows");
  }

  std::cout << "material shaders: " << stat("materialShaderCompileMs") << " ms Slang, "
            << stat("materialPipelineMs") << " ms pipelines\n";
  std::filesystem::remove_all(spirvCache);
  if (failures) return 1;
  std::cout << "PASS: generated material shaders, stand-ins, sharing and release\n";
  return 0;
}
