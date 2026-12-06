#include <atomic>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <string_view>

#include "core/Texture.h"
#include "engine/Camera.h"
#include "engine/Renderer.h"

using namespace whzengine;

namespace {
void ExerciseBusyCommandSlots(whzcore::Context& context) {
  const auto& vk = context.vk();
  auto queue = context.createGraphicsCommandQueue(2, 2);
  std::array<std::shared_ptr<whzcore::Buffer>, 2> scratch;
  for (auto& buffer : scratch)
    buffer = context.createBuffer(64 * 1024 * 1024, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
  for (const auto& buffer : scratch) {
    const auto cmd = queue.startRecordCommands();
    vk.vkCmdFillBuffer(cmd, buffer->vkBuffer(), 0, VK_WHOLE_SIZE, 0);
    queue.endRecordCommands(cmd);
    const VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                              .commandBufferCount = 1,
                              .pCommandBuffers = &cmd};
    queue.submit(&submit);
    queue.goToNextCmdBuffer();
  }
  const bool oldestBusy = queue.hasPendingCommands();
  const auto reused = queue.startRecordCommands();
  queue.endRecordCommands(reused);
  queue.goToNextCmdBuffer();
  queue.waitForCompletion();
  std::cout << "Command slots wrapped with oldest fence "
            << (oldestBusy ? "pending" : "already complete") << '\n';
}
}  // namespace

// Reports which unlabelled check failed.
int Fail(int line) {
  std::cerr << "EngineRendererTest check failed at line " << line << "\n";
  return 1;
}

int main(int argc, char** argv) {
  const Camera projectionCamera({0, 0, 0}, {0, 0, -1}, {0, 1, 0}, .125f, 1e30f, 1.f);
  for (const auto& projection : {projectionCamera.projectionMatrix(),
                                OrthographicProjection(-1, 1, -1, 1, .125, 1e30)}) {
    const auto nearPoint = projection * glm::vec4(0, 0, -.125f, 1);
    const auto farPoint = projection * glm::vec4(0, 0, -1e30f, 1);
    if (std::abs(nearPoint.z / nearPoint.w - 1.f) > 1e-6f ||
        std::abs(farPoint.z / farPoint.w) > 1e-6f ||
        glm::dot(FrustumPlanes(projection)[5], glm::vec4(0, 0, -2e30f, 1)) >= 0.f) {
      throw std::runtime_error("Projection and frustum must use reversed Vulkan depth");
    }
  }
  bool validate = false;
  for (int i = 1; i < argc; ++i) validate |= std::string_view(argv[i]) == "--validate";
  // Own a native offscreen device. This test uses no USD, Hgi or Hydra APIs.
  auto context = std::make_shared<whzcore::Context>(
      nullptr,
      validate ? std::vector<std::string>{"VK_LAYER_KHRONOS_validation"}
               : std::vector<std::string>{},
      std::vector<std::string>{}, std::vector<std::string>{},
      VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
  ExerciseBusyCommandSlots(*context);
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
  RendererCreateInfo info{context, ENGINE_TEST_SHADERS, 2, submit};
  // Submit copies from Sync so the injected failure below can roll back a sync.
  // The transient renderer at the end uses the default deferred copies.
  const auto deferredCopyBytes = info.deferredCopyBytes;
  info.deferredCopyBytes = 0;
  bool rejectCopies = false;
  info.submitBufferCopies = [&](const auto& record) {
    if (rejectCopies) throw std::runtime_error("injected copy failure");
    submit(record);
  };
  auto renderer = std::make_unique<Renderer>(info);
  auto makeScene = [] {
    std::vector<Vertex> vertices;
    for (auto position : std::array<glm::vec3, 4>{
             {{-.8f, -.8f, .5f}, {.8f, -.8f, .5f}, {.8f, .8f, .5f}, {-.8f, .8f, .5f}}}) {
      Vertex vertex{};
      vertex.position = position;
      vertex.normal = {0, 0, 1};
      vertices.push_back(vertex);
    }
    RenderMesh mesh;
    mesh.geometry = MakeRenderGeometry(std::move(vertices), {0, 1, 2, 0, 2, 3});
    mesh.revision = 1;
    mesh.primId = 1;
    RenderScene scene;
    scene.sceneVersion = scene.meshVersion = scene.materialVersion = scene.lightingVersion = 1;
    scene.meshes.emplace("0", std::move(mesh));
    return scene;
  };
  auto scene = makeScene();
  scene.meshes.at("0").displayColor = {.1f, .2f, 1};
  // Ambient-only illumination makes the material's constant diffuse color
  // (0.5 gray) measurable independent of BRDF attenuation; the blue
  // displayColor must not be used because the mesh has a material.
  RenderLight light;
  light.type = RenderLight::Spot;
  light.transform = glm::translate(glm::mat4(1), glm::vec3(0, 0, 2));
  light.color = glm::vec3(0);
  light.ambientColor = glm::vec3(1);
  scene.lights["primary"] = light;
  SurfaceMaterial referenceMaterial;
  referenceMaterial.supported = true;
  referenceMaterial.diffuse = {.5f, .5f, .5f};
  referenceMaterial.emissive = {1, 0, 0};
  referenceMaterial.opacity = 0;
  referenceMaterial.opacityThreshold = 1;
  referenceMaterial.textures[1].file = "separate-roughness";
  referenceMaterial.textures[2].file = "separate-metallic";
  referenceMaterial.textures[5].file = "ignored-opacity";
  scene.materials["reference"] = referenceMaterial;
  scene.meshes.at("0").material = "reference";
  ImageProvider noUnsupportedTextures;
  noUnsupportedTextures.decode = [](const TextureBinding&, int) -> DecodedImage {
    throw std::runtime_error("Reference-incompatible texture must not be decoded");
  };
  renderer->Sync(scene, noUnsupportedTextures);
  std::array<std::shared_ptr<whzcore::Texture>, 4> textures;
  std::array<VkFormat, 4> formats{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT,
                                  VK_FORMAT_R32_SINT, VK_FORMAT_R32_SINT};
  FrameRequest frame;
  frame.camera = {0, 0, 2};
  frame.view = glm::lookAtRH(frame.camera, glm::vec3(0, 0, .5f), glm::vec3(0, 1, 0));
  frame.projection = OrthographicProjection(-1, 1, -1, 1, .1, 10);
  frame.visibleMeshes.insert("0");
  frame.clearColor = {.02f, .02f, .02f, 1};
  for (int i = 0; i < 4; ++i) {
    textures[i] = context->createTexture(
        VK_IMAGE_TYPE_2D, formats[i], 0,
        (i == 1 ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {32, 32, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    frame.outputs[i] = {textures[i]->vkImage(),
                        textures[i]->vkImageView(),
                        formats[i],
                        {32, 32},
                        VK_IMAGE_LAYOUT_UNDEFINED};
  }
  auto pixels =
      context->createReadbackBuffer(32 * 32 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  auto render = [&](int slot, int output = 0) {
    std::shared_ptr<void> lifetime;
    submit([&](VkCommandBuffer cmd) {
      for (int i = 0; i < 4; ++i) {
        auto next = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                           : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        TransitionExternalImage(*context, cmd, frame.outputs[i], next);
        frame.outputs[i].layout = next;
      }
      auto result = renderer->Record(cmd, frame, slot);
      lifetime = result.lifetime;
      TransitionExternalImage(*context, cmd, frame.outputs[output],
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      frame.outputs[output].layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      VkBufferImageCopy copy{};
      copy.imageSubresource = {output == 1 ? VK_IMAGE_ASPECT_DEPTH_BIT
                                          : VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {32, 32, 1};
      context->vk().vkCmdCopyImageToBuffer(cmd, frame.outputs[output].image,
                                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                           pixels->vkBuffer(), 1, &copy);
    });
    pixels->invalidate();
  };
  render(0);
  if (renderer->GetStats().at("ssaoPasses") != 1 ||
      renderer->GetStats().at("shadowPasses") != 1) {
    std::cerr << "SSAO and shadows should run by default\n";
    return 1;
  }
  auto color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (std::abs(int(color[0]) - 128) > 1 || std::abs(int(color[1]) - 128) > 1 ||
      std::abs(int(color[2]) - 128) > 1) {
    std::cerr << "Engine-only deferred output incorrect: " << int(color[0]) << ","
              << int(color[1]) << "," << int(color[2]) << "\n";
    return 1;
  }
  // TAA: the quad's left edge lies at x = 3.2 px, so pixel 3 is 80% covered.
  // Aliased, it is fully lit; resolved over the jitter sequence it converges
  // toward its coverage while the interior stays unchanged. A still image
  // must settle (no flicker) and then freeze.
  {
    auto pixel = [&](int x, int y) {
      return int(static_cast<const unsigned char*>(pixels->map())[(y * 32 + x) * 4]);
    };
    const int aliasedEdge = pixel(3, 16);
    frame.enableTAA = true;
    // One frame starts the history, the next 64 accumulate, then it freezes.
    // Late frames change by at most the 1/n running-average step.
    int previousEdge = -1, lateFlicker = 0;
    for (int i = 0; i < 65; ++i) {
      render(i % 2);
      if (i >= 48)
        lateFlicker = std::max(lateFlicker, std::abs(pixel(3, 16) - previousEdge));
      previousEdge = pixel(3, 16);
    }
    const bool convergedBeforeFreeze = renderer->GetStats().at("taaConverged") == 0;
    render(0);
    const int resolvedEdge = pixel(3, 16), resolvedCenter = pixel(16, 16);
    render(1);
    const int frozenEdge = pixel(3, 16);
    const auto stats = renderer->GetStats();
    // Any change to the frame resumes accumulation.
    frame.clearColor.a = .5f;
    render(0);
    const bool resumed = renderer->GetStats().at("taaConverged") == 0;
    frame.clearColor.a = 1;
    frame.enableTAA = false;
    render(0);
    const int restoredEdge = pixel(3, 16);
    if (aliasedEdge < 120 || resolvedEdge > 120 || resolvedEdge < 70 ||
        std::abs(resolvedCenter - 128) > 2 || restoredEdge != aliasedEdge ||
        lateFlicker > 2 || frozenEdge != resolvedEdge || !convergedBeforeFreeze ||
        stats.at("taaConverged") != 1 || stats.at("taaPasses") != 65 || !resumed ||
        !stats.contains("taaGpuMs")) {
      std::cerr << "TAA did not resolve the edge: aliased " << aliasedEdge << ", resolved "
                << resolvedEdge << ", frozen " << frozenEdge << ", late flicker "
                << lateFlicker << ", center " << resolvedCenter << ", restored "
                << restoredEdge << ", passes " << stats.at("taaPasses") << "\n";
      return 1;
    }
  }
  // Transform-only edits move geometry through per-draw transforms, without
  // rebuilding or re-uploading batches.
  {
    const auto before = renderer->GetStats();
    scene.meshes.at("0").transform = glm::translate(glm::mat4(1), glm::vec3(5, 0, 0));
    ++scene.transformVersion;
    renderer->Sync(scene, noUnsupportedTextures);
    render(0);
    const auto* moved = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
    const bool cleared = moved[2] == 5;
    scene.meshes.at("0").transform = glm::mat4(1);
    ++scene.transformVersion;
    renderer->Sync(scene, noUnsupportedTextures);
    render(0);
    color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
    const auto after = renderer->GetStats();
    if (!cleared || std::abs(int(color[2]) - 128) > 1 ||
        after.at("batchFillMs") != before.at("batchFillMs") ||
        after.at("transformUpdates") !=
            (before.contains("transformUpdates") ? before.at("transformUpdates") : 0) + 2 ||
        !renderer->Pick({0, 0, 0}, {0, 0, 1}, {"0"}).size()) {
      std::cerr << "Transform-only update failed to move the mesh without a rebuild\n";
      return 1;
    }
  }
  // Deformation with the same corner count patches the batch in place.
  {
    const auto before = renderer->GetStats();
    const auto original = scene.meshes.at("0").geometry;
    std::vector<Vertex> shifted(original->vertices.begin(), original->vertices.end());
    for (auto& v : shifted) v.position.x += 5;
    auto deform = [&](std::shared_ptr<const RenderGeometry> geometry) {
      scene.meshes.at("0").geometry = std::move(geometry);
      ++scene.meshes.at("0").revision;
      ++scene.meshVersion;
      renderer->Sync(scene, noUnsupportedTextures);
      render(0);
      return static_cast<const unsigned char*>(pixels->map())[(16 * 32 + 16) * 4 + 2];
    };
    const int movedAway = deform(MakeRenderGeometry(
        shifted, std::vector<uint32_t>(original->indices.begin(), original->indices.end())));
    const int restored = deform(original);
    const auto after = renderer->GetStats();
    if (movedAway != 5 || std::abs(restored - 128) > 1 ||
        after.at("batchFillMs") != before.at("batchFillMs") ||
        after.at("batchPatches") !=
            (before.contains("batchPatches") ? before.at("batchPatches") : 0) + 2) {
      std::cerr << "Deformation did not patch the batch in place: " << movedAway << ","
                << restored << "\n";
      return 1;
    }
  }
  const auto uploads = renderer->GetStats().at("surfaceVertexUploads");
  render(0, 1);
  const auto* depth = static_cast<const float*>(pixels->map());
  const glm::vec4 clip = frame.projection * glm::vec4(0, 0, -1.5, 1);
  if (std::abs(depth[16 * 32 + 16] - clip.z / clip.w) > 1e-6f || depth[0] != kDepthClear) {
    std::cerr << "Native output must preserve reversed depth\n";
    return 1;
  }
  auto hits = renderer->Pick({0, 0, 0}, {0, 0, 1}, {"0"});
  if (hits.empty() || hits.front().primId != 1) return Fail(__LINE__);
  if (renderer->GetStats().at("bindlessRendering") != 1) return Fail(__LINE__);
  frame.enableCulling = false;
  render(1);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (std::abs(int(color[2]) - 128) > 1) return Fail(__LINE__);
  // The preferred light gets the first slot and supplies the ambient fill.
  auto alternate = light;
  alternate.ambientColor = {.2f, .4f, .6f};
  scene.lights["zAlternate"] = alternate;
  ++scene.lightingVersion;
  renderer->Sync(scene, noUnsupportedTextures);
  render(0);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (std::abs(int(color[0]) - 128) > 1) return Fail(__LINE__);
  frame.primaryLightId = "zAlternate";
  render(1);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (std::abs(int(color[0]) - 26) > 1 || std::abs(int(color[1]) - 51) > 1 ||
      std::abs(int(color[2]) - 77) > 1)
    return Fail(__LINE__);
  frame.primaryLightId = "missing";
  render(0);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (std::abs(int(color[0]) - 128) > 1) return Fail(__LINE__);
  scene.lights.clear();
  ++scene.lightingVersion;
  renderer->Sync(scene, noUnsupportedTextures);
  frame.enableCameraLight = false;
  render(1);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (color[0] != 0 || color[1] != 0 || color[2] != 0) {
    std::cerr << "Disabling the camera fallback left hidden illumination\n";
    return 1;
  }
  frame.enableCameraLight = true;
  frame.primaryLightId.clear();
  scene.lights["primary"] = light;
  ++scene.lightingVersion;
  scene.meshes.at("0").selected = true;
  ++scene.meshes.at("0").revision;
  ++scene.meshVersion;
  renderer->Sync(scene, noUnsupportedTextures);
  render(1);
  // The selection outline rings the quad (pixels 3..28) outside its edge:
  // pixel 2 is outlined, pixel 0 lies beyond the 2-pixel radius and the
  // interior keeps its shading.
  auto pixel = [&](int x, int y) {
    return static_cast<const unsigned char*>(pixels->map()) + (y * 32 + x) * 4;
  };
  auto outlined = [](const unsigned char* c) {
    return c[0] == 255 && std::abs(int(c[1]) - 140) <= 1 && std::abs(int(c[2]) - 20) <= 1;
  };
  if (!outlined(pixel(2, 16)) || !outlined(pixel(16, 2)) || outlined(pixel(0, 16)) ||
      std::abs(int(pixel(16, 16)[0]) - 128) > 1 || std::abs(int(pixel(16, 16)[1]) - 128) > 1)
    return Fail(__LINE__);
  scene.meshes.at("0").selected = false;
  ++scene.meshes.at("0").revision;
  ++scene.meshVersion;
  renderer->Sync(scene, noUnsupportedTextures);
  render(1);
  if (std::abs(int(pixel(16, 16)[0]) - 128) > 1 || outlined(pixel(2, 16)))
    return Fail(__LINE__);
  // A spotlight and a point light illuminate different channels. Both blockers
  // miss the camera's center ray and each intercepts only its own light.
  light.transform = glm::inverse(
      glm::lookAtRH(glm::vec3(1, 0, 2), glm::vec3(0, 0, .5f), glm::vec3(0, 1, 0)));
  light.color = {0, 0, .0003f};
  light.ambientColor = glm::vec3(.02f);
  scene.lights["primary"] = light;
  auto point = light;
  point.type = RenderLight::Point;
  point.transform = glm::translate(glm::mat4(1), glm::vec3(-1, 0, 2));
  point.color = {.0003f, 0, 0};
  scene.lights["point"] = point;
  scene.lightingVersion++;
  scene.sceneVersion++;
  renderer->Sync(scene, {});
  // Both instances share geometry, but only the receiver covers the center pixel.
  auto blocker = scene.meshes.at("0");
  blocker.transform = glm::translate(glm::mat4(1), glm::vec3(.4f, 0, .6f)) *
                      glm::scale(glm::mat4(1), glm::vec3(.15f, .15f, 1));
  blocker.primId = 2;
  scene.meshes["blocker"] = blocker;
  frame.visibleMeshes.insert("blocker");
  auto secondBlocker = blocker;
  secondBlocker.transform[3].x = -.35f;
  secondBlocker.primId = 3;
  scene.meshes["secondBlocker"] = secondBlocker;
  frame.visibleMeshes.insert("secondBlocker");
  ++scene.meshVersion;
  ++scene.sceneVersion;
  renderer->Sync(scene, {});
  frame.enableCulling = true;
  frame.enableSSAO = frame.enableShadows = false;
  render(0);
  const std::array<int, 2> unshadowed{color[0], color[2]};
  const double shadowPasses = renderer->GetStats().at("shadowPasses");
  frame.visibleMeshes.erase("secondBlocker");
  frame.enableShadows = true;
  render(1);
  if (unshadowed[0] < 40 || unshadowed[1] < 40 ||
      std::abs(int(color[0]) - unshadowed[0]) > 1 || color[2] > unshadowed[1] / 2 ||
      renderer->GetStats().at("shadowPasses") != shadowPasses + 7) {
    std::cerr << "Spotlight did not cast an independent shadow\n";
    return 1;
  }
  frame.visibleMeshes.insert("secondBlocker");
  render(1);
  if (color[0] > unshadowed[0] / 2 || color[2] > unshadowed[1] / 2) {
    std::cerr << "Point light or spotlight shadow was missing\n";
    return 1;
  }
  frame.enableSSAO = true;
  render(0);
  if (renderer->GetStats().at("surfaceVertexUploads") != uploads ||
      renderer->GetStats().at("ssaoPasses") < 1 ||
      renderer->GetStats().at("shadowPasses") < 1)
    return Fail(__LINE__);
  // Reuse the shadowed slot after disabling effects: both inputs must become
  // neutral again, rather than retaining the previous frame's AO or shadow.
  frame.enableSSAO = frame.enableShadows = false;
  render(1);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (std::abs(int(color[2]) - unshadowed[1]) > 1) {
    std::cerr << "Disabled effects retained stale inputs\n";
    return 1;
  }
  auto directional = light;
  directional.type = RenderLight::Directional;
  directional.color = glm::vec3(2);
  directional.ambientColor = glm::vec3(0);
  scene.lights = {{"sun", directional}};
  ++scene.lightingVersion;
  renderer->Sync(scene, {});
  render(0);
  const int sunlit = color[1];
  frame.enableShadows = true;
  render(0);
  if (sunlit < 40 || color[1] > sunlit / 2) {
    std::cerr << "Directional light failed to shadow the receiver\n";
    return 1;
  }
  // PCSS from a sun-sized light keeps the umbra under the blocker, and a light
  // without size stays unchanged with PCSS selected.
  const int hardShadow = color[1];
  scene.lights["sun"].size = 0;
  frame.shadowFilter = ShadowFilter::PCSS;
  render(0);
  if (color[1] != hardShadow) {
    std::cerr << "PCSS changed the shadow of a light without size\n";
    return 1;
  }
  scene.lights["sun"].size = glm::radians(2.f);
  ++scene.lightingVersion;
  renderer->Sync(scene, {});
  render(0);
  if (color[1] > sunlit / 2) {
    std::cerr << "PCSS lost the directional light's umbra\n";
    return 1;
  }
  frame.shadowFilter = ShadowFilter::PCF;
  scene.lights["sun"].size = 0;
  ++scene.lightingVersion;
  renderer->Sync(scene, {});

  // Move the camera off the vertical ray so it can see underneath the blocker.
  const auto originalView = frame.view;
  frame.view = glm::lookAtRH(glm::vec3(1, 0, 2), glm::vec3(0, 0, .5f), glm::vec3(0, 1, 0));
  scene.meshes["blocker"].transform[3].x = 0;
  ++scene.meshes["blocker"].revision;
  ++scene.meshVersion;
  // A dome whose bright top cap becomes a sun. Rotating the dome's +Y onto +Z
  // places it above the blocker.
  auto capImage = [](glm::vec3 top, glm::vec3 upper, glm::vec3 lower, glm::vec3 bottom) {
    DecodedImage image;
    image.width = 64;
    image.height = 32;
    image.floatingPoint = true;
    for (int y = 0; y < image.height; ++y) {
      const auto c = y == 0 ? top : y == image.height - 1 ? bottom : y < 16 ? upper : lower;
      for (int x = 0; x < image.width; ++x)
        image.floats.insert(image.floats.end(), {c.r, c.g, c.b, 1.f});
    }
    return image;
  };
  ImageProvider sunImages;
  sunImages.decode = [&](const TextureBinding&, int) {
    return capImage(glm::vec3(1000), glm::vec3(.05f), glm::vec3(.05f), glm::vec3(.05f));
  };
  auto dome = directional;
  dome.type = RenderLight::Dome;
  dome.color = glm::vec3(1);
  dome.texture.file = "sun.exr";
  dome.transform = glm::rotate(glm::mat4(1), glm::half_pi<float>(), glm::vec3(1, 0, 0));
  scene.lights = {{"dome", dome}};
  ++scene.lightingVersion;
  renderer->Sync(scene, sunImages);
  frame.enableShadows = false;
  render(0);
  const int skyLit = color[1];
  frame.enableShadows = true;
  render(0);
  if (skyLit < 30 || color[1] > skyLit / 2) {
    std::cerr << "Dome sun failed to shadow the receiver\n";
    return 1;
  }
  frame.view = originalView;

  // A textured dome: red sky (+Y) over blue ground, each with a bright cap that
  // becomes a sun. The plane faces +Z, so rotating the dome's +Y onto +Z lights
  // it red, and the opposite rotation blue. Both halves add the same ambient.
  ImageProvider skyImages;
  int skyDecodes = 0;
  skyImages.decode = [&](const TextureBinding& texture, int) {
    if (texture.file != "sky.exr") throw std::runtime_error("Unexpected dome image");
    ++skyDecodes;
    return capImage({1000, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 0, 1000});
  };
  const auto savedVisible = frame.visibleMeshes;
  frame.visibleMeshes = {"0"};
  frame.enableShadows = false;
  dome.texture.file = "sky.exr";
  auto domeColors = [&](float angle) {
    dome.transform = glm::rotate(glm::mat4(1), angle, glm::vec3(1, 0, 0));
    scene.lights = {{"dome", dome}};
    ++scene.lightingVersion;
    renderer->Sync(scene, skyImages);
    render(0);
    const auto* image = static_cast<const unsigned char*>(pixels->map());
    const auto* center = image + (16 * 32 + 16) * 4;
    return std::array<glm::ivec3, 2>{glm::ivec3(center[0], center[1], center[2]),
                                     glm::ivec3(image[0], image[1], image[2])};
  };
  const auto skyward = domeColors(glm::half_pi<float>());
  const auto groundward = domeColors(-glm::half_pi<float>());
  if (skyDecodes != 1 || skyward[0].r < 40 || skyward[0].b > skyward[0].r / 2 ||
      groundward[0].b < 40 || groundward[0].r > groundward[0].b / 2) {
    std::cerr << "Textured dome orientation incorrect: " << skyward[0].r << ","
              << skyward[0].b << " / " << groundward[0].r << "," << groundward[0].b << " ("
              << skyDecodes << " decodes)\n";
    return 1;
  }
  // The camera looks along -Z, which the +90 degree rotation maps to the blue ground.
  if (skyward[1] != glm::ivec3(0, 0, 255) || groundward[1] != glm::ivec3(255, 0, 0)) {
    std::cerr << "Dome background incorrect: " << skyward[1].r << "," << skyward[1].b
              << " / " << groundward[1].r << "," << groundward[1].b << "\n";
    return 1;
  }
  // The background depends only on the view direction: a camera far from the
  // origin with a small near plane must see the same smooth sky as one at the
  // origin. Un-projecting world-space points quantizes those rays into blocks.
  {
    ImageProvider gradientImages;
    gradientImages.decode = [](const TextureBinding&, int) {
      DecodedImage image;
      image.width = 256;
      image.height = 128;
      image.floatingPoint = true;
      for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x)
          image.floats.insert(image.floats.end(), {(x + .5f) / image.width,
                                                   (y + .5f) / image.height, .5f, 1.f});
      return image;
    };
    dome.texture.file = "gradient.exr";
    dome.transform = glm::mat4(1);
    scene.lights = {{"dome", dome}};
    ++scene.lightingVersion;
    renderer->Sync(scene, gradientImages);
    const auto savedView = frame.view;
    const auto savedProjection = frame.projection;
    const auto savedCamera = frame.camera;
    frame.visibleMeshes.clear();
    frame.projection = PerspectiveProjection(glm::radians(60.0), 1, .01, 1e5);
    auto backgroundFrom = [&](glm::vec3 camera) {
      frame.camera = camera;
      frame.view = glm::lookAtRH(camera, camera + glm::vec3(1, .2f, -1), glm::vec3(0, 1, 0));
      render(0);
      const auto* image = static_cast<const unsigned char*>(pixels->map());
      return std::vector<unsigned char>(image, image + 32 * 32 * 4);
    };
    const auto atOrigin = backgroundFrom(glm::vec3(0));
    const auto farAway = backgroundFrom(glm::vec3(3e4f, 1e4f, -2e4f));
    int worst = 0;
    for (size_t i = 0; i < atOrigin.size(); ++i)
      worst = std::max(worst, std::abs(int(atOrigin[i]) - int(farAway[i])));
    if (worst > 2) {
      std::cerr << "Dome background depends on the camera position: max difference " << worst
                << "\n";
      return 1;
    }
    frame.view = savedView;
    frame.projection = savedProjection;
    frame.camera = savedCamera;
    frame.visibleMeshes = {"0"};
    dome.texture.file = "sky.exr";
  }
  frame.showDomeBackground = false;
  render(0);
  if (static_cast<const unsigned char*>(pixels->map())[2] != 5) {
    std::cerr << "Disabled dome background must keep the clear color\n";
    return 1;
  }
  frame.showDomeBackground = true;
  // An untextured white dome on the gray fallback material reflects about its albedo.
  dome.texture = {};
  dome.transform = glm::mat4(1);
  scene.lights = {{"dome", dome}};
  ++scene.lightingVersion;
  renderer->Sync(scene, {});
  frame.enableSSAO = false;
  render(0);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (std::abs(int(color[1]) - 128) > 12) {
    std::cerr << "Uniform white dome on gray albedo should be near 128: " << int(color[1])
              << "\n";
    return 1;
  }
  // Display encoding: the same linear result, sRGB-encoded for the host.
  const int linearGray = color[1];
  frame.encodeSRGB = true;
  render(0);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  const float linearValue = linearGray / 255.f;
  const int encoded =
      int((1.055f * std::pow(linearValue, 1 / 2.4f) - .055f) * 255.f + .5f);
  if (std::abs(int(color[1]) - encoded) > 2) {
    std::cerr << "sRGB output encoding incorrect: " << int(color[1]) << " != " << encoded
              << "\n";
    return 1;
  }
  frame.encodeSRGB = false;
  frame.enableSSAO = true;
  frame.visibleMeshes = savedVisible;

  // Fill the light array and verify that one extra visible light is capped.
  scene.lights.clear();
  directional.color = glm::vec3(.05f);
  for (uint32_t i = 0; i <= maxLights; ++i)
    scene.lights["sun" + std::to_string(i)] = directional;
  ++scene.lightingVersion;
  renderer->Sync(scene, {});
  frame.enableShadows = true;
  const auto beforeCap = renderer->GetStats().at("shadowPasses");
  render(0);
  if (renderer->GetStats().at("activeLights") != maxLights ||
      renderer->GetStats().at("shadowPasses") != beforeCap + maxLights) {
    std::cerr << "The configured light cap did not bound the shadow passes\n";
    return 1;
  }
  scene.lights.clear();
  ++scene.lightingVersion;
  scene.meshes.clear();
  scene.meshVersion++;
  scene.sceneVersion++;
  renderer->Sync(scene, {});
  render(1);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (color[2] > 10) return Fail(__LINE__);
  auto edits = makeScene();
  SurfaceMaterial a;
  a.supported = true;
  a.revision = 1;
  edits.materials["a"] = a;
  edits.materials["b"] = a;
  edits.meshes["0"].material = "a";
  auto second = edits.meshes.at("0");
  second.material = "b";
  second.primId = 2;
  edits.meshes["second"] = second;
  ++edits.meshVersion;
  ++edits.materialVersion;
  const auto beforeInstances = renderer->GetStats();
  rejectCopies = true;
  try {
    renderer->Sync(edits, {});
    throw std::logic_error("Expected the injected copy failure");
  } catch (const std::runtime_error& error) {
    if (std::string_view(error.what()) != "injected copy failure") throw;
  }
  rejectCopies = false;
  if (!renderer->Pick({0, 0, 0}, {0, 0, 1}, {"0"}).empty())
    throw std::runtime_error("Failed sync exposed an unpublished mesh");
  renderer->Sync(edits, {});
  auto beforeEdit = renderer->GetStats();
  if (beforeEdit.at("surfaceVertexUploads") != beforeInstances.at("surfaceVertexUploads") + 1)
    throw std::runtime_error("Shared instances should prepare one geometry");
  ++edits.lightingVersion;
  renderer->Sync(edits, {});
  renderer->Sync(edits, {});
  if (renderer->GetStats().at("batchFillMs") != beforeEdit.at("batchFillMs"))
    throw std::runtime_error("Unchanged or light-only sync rebuilt batches");
  edits.materials["a"].roughness = .2f;
  ++edits.materials["a"].revision;
  ++edits.materialVersion;
  renderer->Sync(edits, {});
  auto afterEdit = renderer->GetStats();
  if (afterEdit.at("surfaceVertexUploads") != beforeEdit.at("surfaceVertexUploads") ||
      afterEdit.at("surfaceParameterUploads") !=
          beforeEdit.at("surfaceParameterUploads") + 1)
    return Fail(__LINE__);
  edits.meshes["0"].material = "b";
  ++edits.meshes["0"].revision;
  ++edits.meshVersion;
  renderer->Sync(edits, {});
  if (renderer->GetStats().at("surfaceVertexUploads") !=
      beforeEdit.at("surfaceVertexUploads"))
    return Fail(__LINE__);
  // Two textures and picking records in one indirect batch. The closer draw
  // must win both color and IDs, including when frustum culling is enabled.
  edits.meshes["0"].material = "a";
  auto& front = edits.meshes["second"];
  front.transform = glm::translate(glm::mat4(1), glm::vec3(0, 0, .1f));
  front.instanceId = 27;
  ++front.revision;
  edits.materials["a"].textures[0].file = "red";
  edits.materials["b"].textures[0].file = "green";
  // The constant diffuse color multiplies the texture (glTF semantics).
  edits.materials["a"].diffuse = edits.materials["b"].diffuse = glm::vec3(1);
  ++edits.materials["a"].revision;
  ++edits.materials["b"].revision;
  ++edits.meshVersion;
  ++edits.materialVersion;
  edits.lights["primary"] = light;
  edits.lights["primary"].color = glm::vec3(0);
  edits.lights["primary"].ambientColor = glm::vec3(1);
  ++edits.lightingVersion;
  ImageProvider solidTextures;
  solidTextures.decode = [](const TextureBinding& texture, int) {
    DecodedImage image;
    image.bytes = texture.file == "green" ? std::vector<unsigned char>{0, 255, 0, 255}
                                          : std::vector<unsigned char>{255, 0, 0, 255};
    return image;
  };
  renderer->Sync(edits, solidTextures);
  frame.visibleMeshes = {"0", "second"};
  frame.primaryLightId = "primary";
  frame.enableSSAO = frame.enableShadows = false;
  frame.enableCulling = true;
  render(0);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (color[0] != 0 || color[1] < 254 || color[2] != 0) return Fail(__LINE__);
  for (int output : {2, 3}) {
    render(0, output);
    auto id = static_cast<const int32_t*>(pixels->map())[16 * 32 + 16];
    if (id != (output == 2 ? 2 : 27)) return Fail(__LINE__);
  }
  if (renderer->GetStats().at("bindlessBatches") != 1) return Fail(__LINE__);
  frame.visibleMeshes.erase("second");
  render(1);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (color[0] < 254 || color[1] != 0 || color[2] != 0) return Fail(__LINE__);
  // The second draw now moves to slot zero, but must retain its original picking IDs.
  frame.visibleMeshes = {"second"};
  for (int output : {2, 3}) {
    render(1, output);
    auto id = static_cast<const int32_t*>(pixels->map())[16 * 32 + 16];
    if (id != (output == 2 ? 2 : 27)) return Fail(__LINE__);
  }
  frame.visibleMeshes = {"0"};
  const auto beforeUv = renderer->GetStats().at("surfaceVertexUploads");
  edits.materials["b"].textures[0].uvName = "secondary";
  ++edits.materials["b"].revision;
  ++edits.materialVersion;
  renderer->Sync(edits, solidTextures);
  if (renderer->GetStats().at("surfaceVertexUploads") != beforeUv + 1)
    throw std::runtime_error("UV binding change reused incompatible geometry");

  auto& linear = edits.materials["a"];
  auto& srgb = edits.materials["b"];
  linear.textures[0].file = srgb.textures[0].file = "shared-image";
  linear.textures[0].srgb = false;
  srgb.textures[0].srgb = true;
  ++linear.revision;
  ++srgb.revision;
  ++edits.materialVersion;
  const auto beforeSharedImage = renderer->GetStats().at("textureLoads");
  std::atomic_uint decodes{0};
  ImageProvider sharedImage;
  sharedImage.concurrency = 3;
  sharedImage.decodeByFile = true;
  sharedImage.decode = [&](const TextureBinding& binding, int slot) {
    ++decodes;
    return solidTextures.decode(binding, slot);
  };
  renderer->Sync(edits, sharedImage);
  if (decodes != 1 || renderer->GetStats().at("textureLoads") != beforeSharedImage + 2)
    throw std::runtime_error("GPU texture variants did not share the decoded image");

  // Address modes come from the sampler table, so they do not key the image cache.
  const auto beforeWrap = renderer->GetStats();
  srgb.textures[0].wrapS = "clamp";
  ++srgb.revision;
  ++edits.materialVersion;
  renderer->Sync(edits, sharedImage);
  if (decodes != 1 ||
      renderer->GetStats().at("textureLoads") != beforeWrap.at("textureLoads"))
    throw std::runtime_error("A wrap-mode change reloaded the texture");

  // Uploads carry a full mip chain: 16x8 has five levels.
  linear.textures[0].file = "mipped";
  ++linear.revision;
  ++edits.materialVersion;
  ImageProvider mippedImage;
  mippedImage.decode = [](const TextureBinding&, int) {
    DecodedImage image;
    image.width = 16;
    image.height = 8;
    image.bytes.assign(16 * 8 * 4, 128);
    return image;
  };
  renderer->Sync(edits, mippedImage);
  if (renderer->GetStats().at("textureMipLevels") !=
      beforeWrap.at("textureMipLevels") + 5)
    throw std::runtime_error("Texture upload did not generate mips");

  // These distant surfaces round to identical forward float depths. The near
  // draw goes first so the farther draw would overwrite it on a depth tie.
  auto& near = edits.meshes.at("0");
  near.transform = glm::translate(glm::mat4(1), glm::vec3(0, 0, -10000.f)) *
                   glm::scale(glm::mat4(1), glm::vec3(1000, 1000, 1));
  front.transform = near.transform;
  front.transform[3].z -= .01f;
  ++near.revision;
  ++front.revision;
  ++edits.meshVersion;
  renderer->Sync(edits, sharedImage);
  const auto originalProjection = frame.projection;
  frame.projection = PerspectiveProjection(glm::radians(60.0), 1, .1, 1e6);
  frame.visibleMeshes = {"0", "second"};
  frame.enableCulling = false;
  render(0, 2);
  if (static_cast<const int32_t*>(pixels->map())[16 * 32 + 16] != 1) {
    std::cerr << "Reversed depth failed to resolve closely spaced distant surfaces\n";
    return 1;
  }
  frame.projection = originalProjection;
  frame.visibleMeshes = {"0"};
  frame.enableCulling = true;

  renderer.reset();
  // The completion token must retain every resource even if its renderer dies
  // before the command buffer is submitted (including samplers and query pools).
  info.deferredCopyBytes = deferredCopyBytes;
  auto transient = std::make_unique<Renderer>(info);
  transient->Sync(makeScene(), {});
  auto command = queue.getCmdBufferToBegin();
  auto pending = transient->Record(command, frame, 0);
  transient.reset();
  queue.endCmdBuffer(command);
  VkSubmitInfo submitted{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submitted.commandBufferCount = 1;
  submitted.pCommandBuffers = &command;
  queue.submit(&submitted);
  queue.waitForCompletion();
  pending.lifetime.reset();
  std::cout << "PASS: bindless draws, dynamic rendering, frame lifetime, deferred "
               "color, picking, culling/effect toggles and empty clear\n";
}
