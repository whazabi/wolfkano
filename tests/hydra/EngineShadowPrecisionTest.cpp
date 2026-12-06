// Lighting reconstructs world positions from the camera depth. Their float
// rounding (a few ulps of the depth) must not make surfaces shadow
// themselves: the shadow comparison's bias only covers shadow-map rounding.
// The scene resembles the Bistro street, where whole ground triangles turned
// black: a large ground of two triangles, away from the origin, seen from
// far, with a point light close above it and nothing that could cast a
// shadow. Every lit ground pixel must keep its unshadowed brightness, with
// PCF and with PCSS, without TAA (whose jitter hides the error).
#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <string_view>

#include "core/Texture.h"
#include "engine/Depth.h"
#include "engine/Renderer.h"

using namespace whzengine;

int main(int argc, char** argv) {
  bool validate = false;
  for (int i = 1; i < argc; ++i) validate |= std::string_view(argv[i]) == "--validate";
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
  Renderer renderer(RendererCreateInfo{context, ENGINE_TEST_SHADERS, 2, submit});

  const glm::vec3 origin(-14, 3, 0);  // Bistro-like world coordinates
  RenderScene scene;
  scene.sceneVersion = scene.meshVersion = scene.materialVersion = scene.lightingVersion = 1;
  std::vector<Vertex> vertices;
  for (const glm::vec2 corner :
       std::array<glm::vec2, 4>{{{-40, -40}, {40, -40}, {40, 40}, {-40, 40}}}) {
    Vertex vertex{};
    vertex.position = origin + glm::vec3(corner, 0);
    vertex.normal = glm::vec3(0, 0, 1);
    vertices.push_back(vertex);
  }
  RenderMesh ground;
  ground.geometry = MakeRenderGeometry(std::move(vertices), {0, 1, 2, 0, 2, 3});
  ground.revision = 1;
  ground.primId = 1;
  ground.material = "white";
  scene.meshes.emplace("ground", std::move(ground));
  SurfaceMaterial white;
  white.supported = true;
  white.diffuse = glm::vec3(.8f);
  scene.materials["white"] = white;
  RenderLight point;
  point.type = RenderLight::Point;
  point.transform = glm::translate(glm::mat4(1), origin + glm::vec3(0, 0, 1.5f));
  point.color = glm::vec3(3000);
  point.ambientColor = glm::vec3(0);
  point.size = .1f;  // For PCSS
  scene.lights["point"] = point;
  renderer.Sync(scene, {});

  constexpr uint32_t kSize = 256;
  FrameRequest frame;
  frame.camera = origin + glm::vec3(14, -14, 7);
  frame.view = glm::lookAtRH(frame.camera, origin + glm::vec3(0, 0, 0), glm::vec3(0, 0, 1));
  frame.projection = PerspectiveProjection(glm::radians(60.0), 1.0, .1, 1000);
  frame.visibleMeshes.insert("ground");
  frame.clearColor = {0, 0, 0, 1};
  frame.enableSSAO = false;
  frame.enableCameraLight = false;
  frame.lightDistanceScale = 1;
  std::array<std::shared_ptr<whzcore::Texture>, 4> textures;
  const std::array<VkFormat, 4> formats{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT,
                                        VK_FORMAT_R32_SINT, VK_FORMAT_R32_SINT};
  for (int i = 0; i < 4; ++i) {
    textures[i] = context->createTexture(
        VK_IMAGE_TYPE_2D, formats[i], 0,
        (i == 1 ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {kSize, kSize, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    frame.outputs[i] = {textures[i]->vkImage(), textures[i]->vkImageView(), formats[i],
                        {kSize, kSize}, VK_IMAGE_LAYOUT_UNDEFINED};
  }
  auto pixels =
      context->createReadbackBuffer(kSize * kSize * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  auto render = [&] {
    std::shared_ptr<void> lifetime;
    submit([&](VkCommandBuffer cmd) {
      for (int i = 0; i < 4; ++i) {
        auto next = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                           : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        TransitionExternalImage(*context, cmd, frame.outputs[i], next);
        frame.outputs[i].layout = next;
      }
      lifetime = renderer.Record(cmd, frame, 0).lifetime;
      TransitionExternalImage(*context, cmd, frame.outputs[0],
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      frame.outputs[0].layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {kSize, kSize, 1};
      context->vk().vkCmdCopyImageToBuffer(cmd, frame.outputs[0].image,
                                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                           pixels->vkBuffer(), 1, &copy);
    });
    pixels->invalidate();
    const auto* p = static_cast<const unsigned char*>(pixels->map());
    std::vector<int> green(kSize * kSize);
    for (size_t i = 0; i < green.size(); ++i) green[i] = p[i * 4 + 1];
    return green;
  };

  frame.enableShadows = false;
  const auto unshadowed = render();
  int failures = 0;
  for (const auto filter : {ShadowFilter::PCF, ShadowFilter::PCSS}) {
    frame.enableShadows = true;
    frame.shadowFilter = filter;
    const auto shadowed = render();
    int lit = 0, darkened = 0;
    for (size_t i = 0; i < unshadowed.size(); ++i) {
      if (unshadowed[i] < 20) continue;
      ++lit;
      darkened += shadowed[i] < unshadowed[i] * 3 / 4;
    }
    const char* name = filter == ShadowFilter::PCF ? "PCF" : "PCSS";
    std::cout << name << ": " << darkened << " of " << lit
              << " lit ground pixels darkened by shadows\n";
    if (lit < int(kSize * kSize) / 4) {
      std::cerr << "FAIL: too little of the ground is lit to test (" << lit << ")\n";
      ++failures;
    }
    if (darkened > 0) {
      std::cerr << "FAIL: " << name << " shadows a ground without occluders\n";
      ++failures;
    }
  }
  if (failures) return 1;
  std::cout << "PASS: reconstructed positions do not shadow their own surface\n";
  return 0;
}
