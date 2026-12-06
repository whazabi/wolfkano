// M1 of materialx-implementation-plan.md: pipelines that borrow another
// pipeline's layout (one G-buffer pipeline per material shader) and the
// context's persistent pipeline cache.
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "core/DynamicRendering.h"
#include "core/Buffer.h"
#include "core/Pipeline.h"
#include "core/ShaderModule.h"
#include "core/Texture.h"
#include "engine/Renderer.h"

namespace {
int failures = 0;
void Check(bool ok, const char* message) {
  if (!ok) {
    std::cerr << "FAIL: " << message << "\n";
    ++failures;
  }
}
struct Draw {
  float offset, depth;
  int id;
};
}  // namespace

int main() {
  namespace fs = std::filesystem;
  const fs::path cacheFile =
      fs::temp_directory_path() / "whazabi-pipeline-test" / "pipeline.cache";
  fs::remove_all(cacheFile.parent_path());

  {
    whzcore::Context context(nullptr, {}, {}, {}, VK_QUEUE_GRAPHICS_BIT);
    const auto& vk = context.vk();
    Check(context.pipelineCache() != VK_NULL_HANDLE, "context has no pipeline cache");

    const VkExtent2D extent{8, 8};
    const std::vector<VkFormat> formats{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R32_SINT};
    std::vector<std::shared_ptr<whzcore::Texture>> targets;
    for (VkFormat format : formats)
      targets.push_back(context.createTexture(
          VK_IMAGE_TYPE_2D, format, 0,
          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
          {extent.width, extent.height, 1}, 1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));

    const auto vs = context.createShaderModule(ATTACHMENT_SHADER, VK_SHADER_STAGE_VERTEX_BIT,
                                               "vertexMain");
    const auto fs_ = context.createShaderModule(ATTACHMENT_SHADER, VK_SHADER_STAGE_FRAGMENT_BIT,
                                                "fragmentMain");
    const VkShaderStageFlags stages =
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    whzcore::Pipeline::GraphicsPipelineDescriptor desc;
    desc.vertexShader = vs;
    desc.fragmentShader = fs_;
    desc.colorTextureFormats = formats;
    desc.pushConstants = {{stages, 0, sizeof(Draw)}};
    desc.viewport = extent;
    desc.cullMode = VK_CULL_MODE_NONE;
    desc.depthTestEnabled = desc.depthWriteEnabled = false;
    auto base = whzcore::Pipeline::createGraphics(context, desc, "base");

    auto derivedDesc = desc;
    derivedDesc.pushConstants.clear();
    derivedDesc.layoutFrom = base;
    const auto derived = whzcore::Pipeline::createGraphics(context, derivedDesc, "derived");
    Check(derived->vkPipelineLayout() == base->vkPipelineLayout(),
          "layoutFrom did not share the layout");
    Check(&derived->layout() == &base->layout(), "layoutFrom copied layout metadata");
    Check(base->pushConstantStages() == stages && derived->pushConstantStages() == stages,
          "layoutFrom did not preserve the push constant stage mask");

    bool rejected = false;
    try {
      auto invalid = derivedDesc;
      invalid.pushConstants = desc.pushConstants;
      whzcore::Pipeline::createGraphics(context, invalid, "invalid");
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    Check(rejected, "layoutFrom with push constants was accepted");

    // The derived pipeline keeps the borrowed layout alive.
    base.reset();
    auto queue = context.createGraphicsCommandQueue(1, 1);
    const auto readback = context.createReadbackBuffer(
        extent.width * extent.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    auto cmd = queue.startRecordCommands();
    for (auto& target : targets)
      target->transitionImageLayout(cmd, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const std::array<VkClearValue, 2> clears{{{.color = {.float32 = {0, 0, 0, 1}}},
                                              {.color = {.int32 = {-1, 0, 0, 0}}}}};
    const std::array<VkImageView, 2> views{targets[0]->vkImageView(),
                                           targets[1]->vkImageView()};
    whzcore::beginRenderingCmd(vk, cmd, extent, views, VK_NULL_HANDLE, clears,
                               VK_ATTACHMENT_LOAD_OP_CLEAR);
    derived->bind(cmd);
    const Draw draw{0.f, .5f, 7};  // id 7 renders red
    derived->updatePushConstants(cmd, derived->pushConstantStages(), sizeof(draw), &draw);
    vk.vkCmdDraw(cmd, 3, 1, 0, 0);
    vk.vkCmdEndRendering(cmd);
    targets[0]->transitionImageLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {extent.width, extent.height, 1};
    vk.vkCmdCopyImageToBuffer(cmd, targets[0]->vkImage(),
                              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback->vkBuffer(), 1,
                              &copy);
    queue.endRecordCommands(cmd);
    const VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                              .commandBufferCount = 1,
                              .pCommandBuffers = &cmd};
    queue.submit(&submit);
    queue.waitForCompletion();
    readback->invalidate();
    const auto* pixels = static_cast<const unsigned char*>(readback->map());
    const auto* center = pixels + (extent.height / 2 * extent.width + extent.width / 2) * 4;
    Check(center[0] == 255 && center[1] == 0 && center[2] == 0,
          "derived pipeline did not render with the borrowed layout");
    readback->unmap();

    Check(context.savePipelineCache(cacheFile), "saving the pipeline cache failed");
    Check(fs::file_size(cacheFile) > sizeof(VkPipelineCacheHeaderVersionOne),
          "saved pipeline cache is empty");
    Check(!fs::exists(fs::path(cacheFile).concat(".tmp")), "temporary cache file left");
  }

  {
    whzcore::Context context(nullptr, {}, {}, {}, VK_QUEUE_GRAPHICS_BIT);
    Check(context.loadPipelineCache(cacheFile), "a matching cache was not loaded");
    Check(context.pipelineCache() != VK_NULL_HANDLE, "loading lost the cache");
    Check(!context.loadPipelineCache(cacheFile.parent_path() / "missing.cache"),
          "a missing cache file was reported as loaded");

    // A cache from another device (different UUID) must be ignored.
    std::vector<char> data(fs::file_size(cacheFile));
    std::ifstream(cacheFile, std::ios::binary).read(data.data(), std::streamsize(data.size()));
    data[offsetof(VkPipelineCacheHeaderVersionOne, pipelineCacheUUID)] ^= 0x5a;
    const auto foreign = cacheFile.parent_path() / "foreign.cache";
    std::ofstream(foreign, std::ios::binary).write(data.data(), std::streamsize(data.size()));
    Check(!context.loadPipelineCache(foreign), "a foreign cache was loaded");
    Check(context.savePipelineCache(cacheFile), "saving after load failed");
  }
  fs::remove_all(cacheFile.parent_path());

  if (failures) return 1;
  std::cout << "PASS: layoutFrom shares and keeps the layout; pipeline cache round trip "
               "and foreign-cache rejection\n";
  return 0;
}
