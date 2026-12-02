#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "BS_thread_pool.hpp"
#include "engine/AsyncDataUploader.h"
#include "engine/CullingComputePass.h"
#include "engine/GLTFLoader.h"

namespace whzexample {

// The mesh examples pack draw data once during setup in glTF import order.
class MeshUpload {
 public:
  explicit MeshUpload(const whzengine::RenderScene& scene);

  uint32_t MeshCount() const { return static_cast<uint32_t>(_draws.size()); }
  std::vector<int32_t> BaseColorTextures() const;
  std::vector<whzengine::CullingComputePass::MeshBBoxBuffer> Bounds() const;

  // Output order is vertices, indices, materials, indirect commands.
  void UploadIndirect(const whzcore::Context& context,
                      whzcore::CommandQueueManager& queue, VkCommandBuffer cmd,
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

// The caller sizes textures and installs placeholder descriptors before decoding.
void QueueTextures(const whzengine::GLTFScene& asset, const whzcore::Context& context,
                   BS::thread_pool<BS::tp::pause>& pool,
                   whzengine::AsyncDataUploader& uploader,
                   std::vector<std::shared_ptr<whzcore::Texture>>& textures);

}  // namespace whzexample
