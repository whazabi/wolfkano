#pragma once

#include <cstdint>
#include <future>
#include <memory>
#include <span>
#include <vector>

#include "BS_thread_pool.hpp"
#include "engine/CullingComputePass.h"
#include "engine/GLTFLoader.h"

namespace whzexample {

// The mesh examples pack draw data once during setup in glTF import order.
class MeshUpload {
 public:
  explicit MeshUpload(const whzengine::RenderScene& scene);

  uint32_t MeshCount() const { return static_cast<uint32_t>(_draws.size()); }
  std::vector<int32_t> BaseColorTextures() const;
  std::vector<int32_t> IndirectTextureImages() const;
  std::vector<whzengine::CullingComputePass::MeshBBoxBuffer> Bounds() const;

  // Output order is vertices, indices, materials, indirect commands.
  void UploadIndirect(const whzcore::Context& context,
                      whzcore::CommandQueueManager& queue, VkCommandBuffer cmd,
                      std::span<const int32_t> textureImages,
                      std::vector<std::shared_ptr<whzcore::Buffer>>& buffers) const;
  // Output order is vertices, indices, materials.
  void UploadOptimized(const whzcore::Context& context,
                       whzcore::CommandQueueManager& queue, VkCommandBuffer cmd,
                       std::vector<std::shared_ptr<whzcore::Buffer>>& buffers) const;
  // Each mesh gets a vertex/index pair, followed by the shared material buffer.
  void UploadPerMesh(const whzcore::Context& context, whzcore::CommandQueueManager& queue,
                     VkCommandBuffer cmd,
                     std::vector<std::shared_ptr<whzcore::Buffer>>& buffers) const;

 private:
  struct Draw {
    std::shared_ptr<const whzengine::RenderGeometry> geometry;
    int32_t material;
  };
  std::vector<Draw> _draws;
  std::vector<whzengine::Material> _materials;
};

void UploadTextures(const whzengine::GLTFScene& asset, const whzcore::Context& context,
                    whzcore::CommandQueueManager& queue, VkCommandBuffer cmd,
                    std::vector<std::shared_ptr<whzcore::Texture>>& textures);

class IndirectTextures {
 public:
  IndirectTextures(const whzcore::Context& context, const whzengine::GLTFScene& asset,
                   std::span<const int32_t> textureImages, uint32_t frameSlots,
                   BS::thread_pool<BS::tp::pause>& workers);

  uint32_t capacity() const { return static_cast<uint32_t>(_textures.size()); }

  // Call after the frame slot's fence has completed and before binding its set.
  void record(VkCommandBuffer cmd, uint32_t slot, const whzcore::Pipeline& pipeline,
              VkDescriptorSet set);

 private:
  struct Frame {
    uint64_t generation = 0;
    std::vector<std::shared_ptr<whzcore::Buffer>> staging;
  };

  const whzcore::Context& _context;
  std::vector<std::shared_future<whzengine::DecodedImage>> _pending;
  std::vector<std::shared_ptr<whzcore::Texture>> _textures;
  std::shared_ptr<whzcore::Texture> _fallback;
  std::vector<Frame> _frames;
  uint64_t _generation = 0;
};

}  // namespace whzexample
