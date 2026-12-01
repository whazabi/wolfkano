// GPU skinning through the engine renderer: Sync a skinned mesh, record frames
// and read back prim IDs. The rest pose lies outside the view, so the mesh is
// visible only when the skinning pass and the posed culling bounds work.
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <string>

#include "core/Texture.h"
#include "engine/Renderer.h"
#include "engine/Skinning.h"

using namespace whzengine;

int main(int argc, char** argv) {
  const bool validate = argc > 1 && std::string(argv[1]) == "--validate";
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

  // Rest quad of half-width .3 centered at x = 5, far right of the view.
  const std::vector<glm::vec3> points{{4.7f, -.3f, .5f}, {5.3f, -.3f, .5f},
                                      {5.3f, .3f, .5f}, {4.7f, .3f, .5f}};
  const std::vector<uint32_t> indices{0, 1, 2, 0, 2, 3};
  auto geometry = std::make_shared<RenderGeometry>();
  geometry->points = points;
  geometry->indices = indices;
  // Every point: half joint 0, half joint 1, and blend shape 0 moves it +.5 in x.
  const std::vector<glm::vec2> influences{{0, .5f}, {1, .5f}, {0, .5f}, {1, .5f},
                                          {0, .5f}, {1, .5f}, {0, .5f}, {1, .5f}};
  const std::vector<glm::vec4> offsets(4, glm::vec4(.5f, 0, 0, 0));
  const std::vector<glm::ivec2> ranges{{0, 1}, {1, 2}, {2, 3}, {3, 4}};
  const std::vector<uint32_t> joints{0, 1};
  auto skin = std::make_shared<RenderSkin>();
  skin->influences = influences;
  skin->influencesPerPoint = 2;
  skin->blendShapeOffsets = offsets;
  skin->blendShapeOffsetRanges = ranges;
  skin->joints = joints;
  skin->blendShapeReach = .5f;

  struct Pose {
    std::vector<glm::mat4> joints;
    std::vector<float> weights;
  };
  auto translate = [](float x) { return glm::translate(glm::mat4(1), glm::vec3(x, 0, 0)); };
  // Expected quad centers: -.5, 0 (weights average the joints), +.5 (blend shape).
  const std::array<Pose, 3> poses{{{{translate(-5.5f), translate(-5.5f)}, {0}},
                                   {{translate(-5.5f), translate(-4.5f)}, {0}},
                                   {{translate(-5), translate(-5)}, {1}}}};
  const std::array<int, 3> columns{8, 16, 24};

  RenderScene scene;
  scene.sceneVersion = scene.meshVersion = scene.materialVersion = scene.lightingVersion = 1;
  RenderMesh mesh;
  mesh.geometry = geometry;
  mesh.skin = skin;
  mesh.revision = 1;
  mesh.primId = 7;
  auto setPose = [&](const Pose& pose) {
    auto& m = scene.meshes["skinned"];
    m.pose.joints = pose.joints;
    m.pose.blendShapeWeights = pose.weights;
  };
  scene.meshes.emplace("skinned", mesh);
  setPose(poses[0]);
  RenderLight light;
  light.type = RenderLight::Point;
  light.transform = glm::translate(glm::mat4(1), glm::vec3(0, 0, 2));
  scene.lights["light"] = light;
  ImageProvider images;
  renderer.Sync(scene, images);

  FrameRequest frame;
  frame.camera = {0, 0, 2};
  frame.view = glm::lookAtRH(frame.camera, glm::vec3(0, 0, .5f), glm::vec3(0, 1, 0));
  frame.projection = OrthographicProjection(-1, 1, -1, 1, .1, 10);
  frame.visibleMeshes.insert("skinned");
  frame.clearPrimId = -1;
  std::array<std::shared_ptr<whzcore::Texture>, 4> textures;
  const std::array<VkFormat, 4> formats{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT,
                                        VK_FORMAT_R32_SINT, VK_FORMAT_R32_SINT};
  for (int i = 0; i < 4; ++i) {
    textures[i] = context->createTexture(
        VK_IMAGE_TYPE_2D, formats[i], 0,
        (i == 1 ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {32, 32, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    frame.outputs[i] = {textures[i]->vkImage(), textures[i]->vkImageView(), formats[i],
                        {32, 32}, VK_IMAGE_LAYOUT_UNDEFINED};
  }
  auto pixels = context->createReadbackBuffer(32 * 32 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  // Render into a slot and return the prim ID row through the view center.
  auto render = [&](int slot) {
    std::shared_ptr<void> lifetime;  // Keeps frame resources until completion.
    submit([&](VkCommandBuffer cmd) {
      for (int i = 0; i < 4; ++i) {
        const auto next = i == 1 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                 : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        TransitionExternalImage(*context, cmd, frame.outputs[i], next);
        frame.outputs[i].layout = next;
      }
      lifetime = renderer.Record(cmd, frame, slot).lifetime;
      TransitionExternalImage(*context, cmd, frame.outputs[2],
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      frame.outputs[2].layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {32, 32, 1};
      context->vk().vkCmdCopyImageToBuffer(cmd, frame.outputs[2].image,
                                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                           pixels->vkBuffer(), 1, &copy);
    });
    pixels->invalidate();
    const auto* ids = static_cast<const int*>(pixels->map()) + 16 * 32;
    return std::vector<int>(ids, ids + 32);
  };
  int failures = 0;
  auto expectAt = [&](const std::vector<int>& row, int column, const std::string& what) {
    std::string seen;
    for (int id : row) seen += id == 7 ? '#' : '.';
    const bool ok = row[size_t(column)] == 7 &&
                    row[size_t(column == 16 ? 8 : 16)] != 7 &&
                    row[size_t(column == 24 ? 8 : 24)] != 7;
    std::cout << (ok ? "ok   " : "FAIL ") << what << ": " << seen << "\n";
    if (!ok) ++failures;
  };

  expectAt(render(0), columns[0], "initial pose (culling uses posed bounds)");
  const auto afterSync = renderer.GetStats();
  for (size_t i = 1; i < poses.size(); ++i) {
    setPose(poses[i]);
    ++scene.poseVersion;
    ++scene.sceneVersion;
    renderer.Sync(scene, images);
    expectAt(render(int(i % 2)), columns[i],
             i == 1 ? "weighted joints, slot 1" : "blend shape, slot 0");
  }
  // A pose-only change must not rebuild or patch batches.
  const auto stats = renderer.GetStats();
  auto stat = [](const std::map<std::string, double>& s, const char* name) {
    const auto it = s.find(name);
    return it == s.end() ? 0.0 : it->second;
  };
  if (stat(stats, "batchFillMs") != stat(afterSync, "batchFillMs") ||
      stat(stats, "batchPatches") != stat(afterSync, "batchPatches") ||
      stat(stats, "poseUpdates") != stat(afterSync, "poseUpdates") + 2) {
    std::cerr << "FAIL: pose updates rebuilt geometry\n";
    ++failures;
  }
  // A static frame does not skin again; picking uses the current pose.
  const double dispatches = stat(stats, "skinningDispatches");
  render(1);
  if (stat(renderer.GetStats(), "skinningDispatches") != dispatches) {
    std::cerr << "FAIL: static frame dispatched skinning\n";
    ++failures;
  }
  const auto hits = renderer.Pick({.5f, 0, 0}, {0, 0, 1}, {"skinned"});
  const auto misses = renderer.Pick({5, 0, 0}, {0, 0, 1}, {"skinned"});
  if (hits.empty() || hits.front().primId != 7 || !misses.empty()) {
    std::cerr << "FAIL: picking ignores the pose\n";
    ++failures;
  }
  // A rebuilt batch (new mesh revision) is skinned again from its rest corners.
  ++scene.meshes["skinned"].revision;
  ++scene.meshVersion;
  renderer.Sync(scene, images);
  expectAt(render(0), columns[2], "after mesh resync");
  if (failures) return 1;
  std::cout << "PASS: GPU skinning\n";
  return 0;
}
