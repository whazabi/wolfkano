#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>

#include "core/Texture.h"
#include "engine/RenderModel.h"
#include "engine/Renderer.h"

using namespace whzengine;
int main(int argc, char**) {
  // Own a native offscreen device. This test uses no USD, Hgi or Hydra APIs.
  auto host = std::make_shared<whzcore::Context>(
      nullptr,
      argc > 1 ? std::vector<std::string>{"VK_LAYER_KHRONOS_validation"}
               : std::vector<std::string>{},
      std::vector<std::string>{}, std::vector<std::string>{},
      VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT);
  auto queue = host->createGraphicsCommandQueue(1, 1);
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
  whzcore::VulkanDeviceBinding binding{
      host->instance(), host->physicalDevice().vkPhysicalDevice(), host->device(),
      host->graphicsQueue(), host->graphicsQueueFamily()};
  auto device = std::make_shared<whzcore::Context>(binding);
  auto otherDevice = std::make_shared<whzcore::Context>(binding);
  otherDevice.reset();
  RendererCreateInfo info{device, ENGINE_TEST_SHADERS, 2, submit};
  auto renderer = std::make_unique<Renderer>(info);
  auto model = std::make_shared<Model>();
  Mesh mesh;
  for (auto position : std::vector<glm::vec3>{
           {-.8f, -.8f, .5f}, {.8f, -.8f, .5f}, {.8f, .8f, .5f}, {-.8f, .8f, .5f}}) {
    Vertex v;
    v.position = position;
    v.normal = {0, 0, 1};
    mesh.vertices.push_back(v);
  }
  mesh.indices = {0, 1, 2, 0, 2, 3};
  model->meshes.push_back(mesh);
  auto scene = MakeRenderScene(model);
  scene.meshes.at("0").displayColor = {.1f, .2f, 1};
  renderer->Sync(scene, {});
  std::array<std::shared_ptr<whzcore::Texture>, 4> textures;
  std::array<VkFormat, 4> formats{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT,
                                  VK_FORMAT_R32_SINT, VK_FORMAT_R32_SINT};
  FrameRequest frame;
  frame.camera = {0, 0, 2};
  frame.visibleMeshes.insert("0");
  frame.clearColor = {.02f, .02f, .02f, 1};
  for (int i = 0; i < 4; ++i) {
    textures[i] = device->createTexture(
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
      device->createReadbackBuffer(32 * 32 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  auto render = [&](int slot) {
    std::shared_ptr<void> lifetime;
    submit([&](VkCommandBuffer cmd) {
      for (int i = 0; i < 4; ++i) {
        auto next = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                           : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        TransitionExternalImage(*device, cmd, frame.outputs[i], next);
        frame.outputs[i].layout = next;
      }
      auto result = renderer->Record(cmd, frame, slot);
      lifetime = result.lifetime;
      TransitionExternalImage(*device, cmd, frame.outputs[0],
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      frame.outputs[0].layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {32, 32, 1};
      device->vk().vkCmdCopyImageToBuffer(cmd, frame.outputs[0].image,
                                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                          pixels->vkBuffer(), 1, &copy);
    });
    pixels->invalidate();
  };
  render(0);
  auto color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (color[2] < 240 || color[0] > 40) {
    std::cerr << "Engine-only deferred output incorrect: " << int(color[0]) << ","
              << int(color[1]) << "," << int(color[2]) << "\n";
    return 1;
  }
  const auto uploads = renderer->GetStats().at("surfaceVertexUploads");
  auto hits = renderer->Pick({0, 0, 0}, {0, 0, 1}, {"0"});
  if (hits.empty() || hits.front().primId != 1) return 1;
  frame.enableCulling = false;
  render(1);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (color[2] < 240) return 1;
  RenderLight sun;
  sun.type = RenderLight::Directional;
  sun.transform[2] = {0, 0, 1, 0};
  scene.lights["sun"] = sun;
  scene.lightingVersion++;
  scene.sceneVersion++;
  renderer->Sync(scene, {});
  // A light-side blocker is behind the receiver in this identity camera.
  // Both instances share geometry, but only the receiver is camera-visible.
  auto blocker = scene.meshes.at("0");
  blocker.transform = glm::translate(glm::mat4(1), glm::vec3(0, 0, .2f)) *
                      glm::scale(glm::mat4(1), glm::vec3(.3f, .3f, 1));
  blocker.primId = 2;
  scene.meshes["blocker"] = blocker;
  frame.visibleMeshes.insert("blocker");
  ++scene.meshVersion;
  ++scene.sceneVersion;
  renderer->Sync(scene, {});
  frame.enableCulling = true;
  render(0);
  const int unshadowed =
      static_cast<const unsigned char*>(pixels->map())[(16 * 32 + 16) * 4 + 2];
  frame.enableShadows = true;
  render(1);
  const int shadowed =
      static_cast<const unsigned char*>(pixels->map())[(16 * 32 + 16) * 4 + 2];
  if (unshadowed < 40 || shadowed > unshadowed / 2) {
    std::cerr << "Shared shadow pass failed: " << unshadowed << " -> " << shadowed
              << "\n";
    return 1;
  }
  frame.enableSSAO = true;
  render(0);
  if (renderer->GetStats().at("surfaceVertexUploads") != uploads ||
      renderer->GetStats().at("ssaoPasses") < 1 ||
      renderer->GetStats().at("shadowPasses") < 1)
    return 1;
  scene.meshes.clear();
  scene.meshVersion++;
  scene.sceneVersion++;
  renderer->Sync(scene, {});
  render(1);
  color = static_cast<const unsigned char*>(pixels->map()) + (16 * 32 + 16) * 4;
  if (color[2] > 10) return 1;
  auto edits = MakeRenderScene(model);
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
  renderer->Sync(edits, {});
  auto beforeEdit = renderer->GetStats();
  edits.materials["a"].roughness = .2f;
  ++edits.materials["a"].revision;
  ++edits.materialVersion;
  renderer->Sync(edits, {});
  auto afterEdit = renderer->GetStats();
  if (afterEdit.at("surfaceVertexUploads") != beforeEdit.at("surfaceVertexUploads") ||
      afterEdit.at("surfaceParameterUploads") !=
          beforeEdit.at("surfaceParameterUploads") + 1)
    return 1;
  edits.meshes["0"].material = "b";
  ++edits.meshes["0"].revision;
  ++edits.meshVersion;
  renderer->Sync(edits, {});
  if (renderer->GetStats().at("surfaceVertexUploads") !=
      beforeEdit.at("surfaceVertexUploads"))
    return 1;
  renderer.reset();
  // The completion token must retain every resource even if its renderer dies
  // before the command buffer is submitted (including samplers and query pools).
  auto transient = std::make_unique<Renderer>(info);
  transient->Sync(MakeRenderScene(model), {});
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
  textures = {};
  pixels.reset();
  device.reset();
  // Borrowed renderer destruction must not invalidate the host device.
  auto buffer = host->createPersistentBuffer(16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
  uint32_t value = 42;
  buffer->copyDataToBuffer(&value, 4);
  buffer->upload();
  std::cout << "PASS: native engine without Hydra, borrowed-device lifetime, deferred "
               "color, picking, culling/effect toggles and empty clear\n";
}
