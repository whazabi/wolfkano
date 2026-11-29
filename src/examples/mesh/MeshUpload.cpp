#include "MeshUpload.h"

#include <meshoptimizer.h>

#include <string>
#include <utility>

#include "core/Buffer.h"
#include "core/Texture.h"

namespace whzexample {
using whzengine::DecodedImage;
using whzengine::IndirectDrawAndMeshData;
using whzengine::Material;
using whzengine::Vertex;

namespace {
DecodedImage DecodeImage(const whzengine::GLTFScene& asset, size_t index) {
  whzengine::TextureBinding binding;
  binding.file = std::to_string(index);
  return asset.images.decode(binding, 0);
}

std::shared_ptr<whzcore::Texture> CreateTexture(const whzcore::Context& context,
                                                const DecodedImage& image, size_t index) {
  return context.createTexture(
      VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
          VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
      {static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height), 1}, 1, 1,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, VK_SAMPLE_COUNT_1_BIT,
      std::to_string(index));
}
}  // namespace

MeshUpload::MeshUpload(const whzengine::RenderScene& scene) {
  _materials.reserve(scene.materials.size());
  for (size_t index = 0; index < scene.materials.size(); ++index) {
    const auto& material = scene.materials.at(std::to_string(index));
    auto texture = [&](size_t slot) {
      const auto& binding = material.textures[slot];
      return binding.file.empty() ? -1 : std::stoi(binding.file);
    };
    Material packed{};
    packed.baseColorTextureId = texture(0);
    packed.baseColorSamplerId = 0;
    packed.metallicRoughnessTextureId = texture(1);
    packed.normalTextureId = texture(3);
    packed.emissiveTextureId = texture(4);
    packed.metallicFactor = material.metallic;
    packed.roughnessFactor = material.roughness;
    packed.baseColor = glm::vec4(material.diffuse, material.opacity);
    _materials.push_back(packed);
  }
  _draws.reserve(scene.meshes.size());
  // Numeric keys follow the import order; map iteration is lexicographic.
  for (size_t index = 0; index < scene.meshes.size(); ++index) {
    const auto& mesh = scene.meshes.at(std::to_string(index));
    _draws.push_back({mesh.geometry, std::stoi(mesh.material)});
  }
}

std::vector<int32_t> MeshUpload::BaseColorTextures() const {
  std::vector<int32_t> slots;
  slots.reserve(_draws.size());
  for (const auto& draw : _draws)
    slots.push_back(draw.material < 0 ? -1
                                      : _materials.at(draw.material).baseColorTextureId);
  return slots;
}

std::vector<whzengine::CullingComputePass::MeshBBoxBuffer> MeshUpload::Bounds() const {
  std::vector<whzengine::CullingComputePass::MeshBBoxBuffer> bounds;
  bounds.reserve(_draws.size());
  for (const auto& draw : _draws) {
    const auto vertices = draw.geometry->vertices;
    auto min = vertices.front().position;
    auto max = min;
    for (const auto& vertex : vertices.subspan(1)) {
      min = glm::min(min, vertex.position);
      max = glm::max(max, vertex.position);
    }
    const auto extents = (max - min) * 0.5f;
    bounds.push_back({glm::vec4(min + extents, 1), glm::vec4(extents, 1)});
  }
  return bounds;
}

void MeshUpload::UploadIndirect(
    const whzcore::Context& ctx, whzcore::CommandQueueManager& queueMgr,
    VkCommandBuffer cmdBuffer,
    std::vector<std::shared_ptr<whzcore::Buffer>>& buffers) const {
  VkDeviceSize vertexBytes = 0;
  VkDeviceSize indexBytes = 0;
  for (const auto& draw : _draws) {
    vertexBytes += draw.geometry->vertices.size_bytes();
    indexBytes += draw.geometry->indices.size_bytes();
  }

  // Vertex Buffer
  buffers.emplace_back(ctx.createBuffer(vertexBytes,
#if defined(VK_KHR_buffer_device_address)
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        VMA_MEMORY_USAGE_GPU_ONLY, "vertex"));

  // Index buffer
  buffers.emplace_back(ctx.createBuffer(
      indexBytes,
#if defined(VK_KHR_buffer_device_address)
      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
          VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
      VMA_MEMORY_USAGE_GPU_ONLY, "index"));

  VkDeviceSize currentVertexStartingIndex = 0;
  VkDeviceSize currentIndexStartingIndex = 0;
  uint32_t firstIndex = 0;
  uint32_t firstInstance = 0;
  std::vector<IndirectDrawAndMeshData> indirectDrawData;
  indirectDrawData.reserve(_draws.size());
  for (uint32_t meshId = 0; const auto& draw : _draws) {
    size_t verticesSize = draw.geometry->vertices.size_bytes();
    ctx.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers[0].get(),
                          reinterpret_cast<const void*>(draw.geometry->vertices.data()),
                          verticesSize, currentVertexStartingIndex);
    currentVertexStartingIndex += verticesSize;

    const auto indicesSize = draw.geometry->indices.size_bytes();
    ctx.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers[1].get(),
                          reinterpret_cast<const void*>(draw.geometry->indices.data()),
                          indicesSize, currentIndexStartingIndex);
    currentIndexStartingIndex += indicesSize;

    indirectDrawData.emplace_back(IndirectDrawAndMeshData{
        .command =
            {
                .indexCount = static_cast<uint32_t>(draw.geometry->indices.size()),
                .instanceCount = 1,
                .firstIndex = firstIndex,
                .vertexOffset = static_cast<int>(firstInstance),
                .firstInstance = 0,
            },
        .meshIndex = static_cast<uint32_t>(meshId),
        .materialIndex = draw.material,
    });

    firstIndex += draw.geometry->indices.size();
    firstInstance += draw.geometry->vertices.size();

    ++meshId;
  }

  // Material buffer
  const auto materialSize = sizeof(Material) * _materials.size();

  buffers.emplace_back(ctx.createBuffer(materialSize,
#if defined(VK_KHR_buffer_device_address)
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        VMA_MEMORY_USAGE_GPU_ONLY, "materials"));

  ctx.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers[2].get(),
                        reinterpret_cast<const void*>(_materials.data()), materialSize);

  // Indirect draw parameters buffer
  const auto indirectBufferSize =
      sizeof(IndirectDrawAndMeshData) * indirectDrawData.size();
  buffers.emplace_back(ctx.createBuffer(indirectBufferSize,
#if defined(VK_KHR_buffer_device_address)
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                            VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                                        VMA_MEMORY_USAGE_GPU_ONLY, "indirect draw"));

  ctx.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers[3].get(),
                        reinterpret_cast<const void*>(indirectDrawData.data()),
                        indirectBufferSize);
}
void MeshUpload::UploadOptimized(
    const whzcore::Context& context, whzcore::CommandQueueManager& queueMgr,
    VkCommandBuffer cmdBuffer,
    std::vector<std::shared_ptr<whzcore::Buffer>>& buffers) const {
  std::vector<Vertex> vertexData;
  size_t totalIndices = 0;
  for (const auto& draw : _draws) totalIndices += draw.geometry->indices.size();
  vertexData.reserve(totalIndices);
  for (const auto& draw : _draws)
    for (uint32_t index : draw.geometry->indices)
      vertexData.emplace_back(draw.geometry->vertices[index]);
  const size_t indexCount = vertexData.size();
  std::vector<uint32_t> remap(indexCount);
  size_t vertexCount = meshopt_generateVertexRemap(
      remap.data(), nullptr, indexCount, vertexData.data(), indexCount, sizeof(Vertex));

  std::vector<Vertex> vertices;
  vertices.resize(vertexCount);
  std::vector<unsigned int> indices;
  indices.resize(indexCount);
  meshopt_remapIndexBuffer(indices.data(), nullptr, indexCount, &remap[0]);
  meshopt_remapVertexBuffer(vertices.data(), vertexData.data(), indexCount,
                            sizeof(Vertex), &remap[0]);
  meshopt_optimizeVertexCache(indices.data(), indices.data(), indexCount, vertexCount);
  meshopt_optimizeOverdraw(indices.data(), indices.data(), indexCount,
                           &vertices[0].position.x, vertexCount, sizeof(Vertex), 1.05f);
  meshopt_optimizeVertexFetch(vertices.data(), indices.data(), indexCount,
                              vertices.data(), vertexCount, sizeof(Vertex));
  // Vertex buffer
  const auto verticesSize = sizeof(Vertex) * vertices.size();
  buffers.emplace_back(context.createBuffer(verticesSize,
#if defined(VK_KHR_buffer_device_address)
                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                            VMA_MEMORY_USAGE_GPU_ONLY, "vertex"));

  // Upload vertices
  context.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers.back().get(),
                            reinterpret_cast<const void*>(vertices.data()), verticesSize);

  // Index buffer
  const auto indicesSize = sizeof(uint32_t) * indices.size();
  buffers.emplace_back(context.createBuffer(
      indicesSize,
#if defined(VK_KHR_buffer_device_address)
      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
          VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
      VMA_MEMORY_USAGE_GPU_ONLY, "index"));

  // Upload indices
  context.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers.back().get(),
                            reinterpret_cast<const void*>(indices.data()), indicesSize);

  // Material buffer
  const auto materialSize = sizeof(Material) * _materials.size();
  buffers.emplace_back(context.createBuffer(materialSize,
#if defined(VK_KHR_buffer_device_address)
                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                            VMA_MEMORY_USAGE_GPU_ONLY, "materials"));

  // Upload materials
  context.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers.back().get(),
                            reinterpret_cast<const void*>(_materials.data()),
                            materialSize);
}

void MeshUpload::UploadPerMesh(
    const whzcore::Context& context, whzcore::CommandQueueManager& queueMgr,
    VkCommandBuffer cmdBuffer,
    std::vector<std::shared_ptr<whzcore::Buffer>>& buffers) const {
  for (uint32_t meshId = 0; const auto& draw : _draws) {
    const auto verticesSize = draw.geometry->vertices.size_bytes();

    // Vertex buffer
    buffers.emplace_back(context.createBuffer(
        verticesSize,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
#if defined(VK_KHR_buffer_device_address)
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY, "Mesh " + std::to_string(meshId) + " vertex buffer"));

    // Upload vertices
    context.uploadToGPUBuffer(
        queueMgr, cmdBuffer, buffers.back().get(),
        reinterpret_cast<const void*>(draw.geometry->vertices.data()), verticesSize);

    // Index buffer
    const auto indicesSize = draw.geometry->indices.size_bytes();
    buffers.emplace_back(context.createBuffer(
        indicesSize,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
#if defined(VK_KHR_buffer_device_address)
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY, "Mesh " + std::to_string(meshId) + " index buffer"));

    // Upload indices
    context.uploadToGPUBuffer(
        queueMgr, cmdBuffer, buffers.back().get(),
        reinterpret_cast<const void*>(draw.geometry->indices.data()), indicesSize);

    ++meshId;
  }

  // Material buffer
  const auto materialSize = sizeof(Material) * _materials.size();
  // TODO need to implement specialized pipeline for this case
  if (materialSize > 0) {
    buffers.emplace_back(context.createBuffer(
        materialSize,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
#if defined(VK_KHR_buffer_device_address)
            | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
#endif
        ,
        VMA_MEMORY_USAGE_GPU_ONLY, "Material buffer"));

    // Upload materials
    context.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers.back().get(),
                              reinterpret_cast<const void*>(_materials.data()),
                              materialSize);
  }
}

void UploadTextures(const whzengine::GLTFScene& asset, const whzcore::Context& context,
                    whzcore::CommandQueueManager& queue, VkCommandBuffer cmd,
                    std::vector<std::shared_ptr<whzcore::Texture>>& textures) {
  textures.reserve(textures.size() + asset.imageCount);
  for (size_t index = 0; index < asset.imageCount; ++index) {
    const auto image = DecodeImage(asset, index);
    auto texture = CreateTexture(context, image, index);
    auto staging = context.createStagingBuffer(
        texture->vkDeviceSize(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, std::to_string(index));
    texture->uploadAndGenMips(cmd, staging.get(), image.BytePixels().data());
    queue.disposeWhenSubmitCompletes(std::move(staging));
    textures.push_back(std::move(texture));
  }
}

void QueueTextures(const whzengine::GLTFScene& asset, const whzcore::Context& context,
                   BS::thread_pool<BS::tp::pause>& pool,
                   whzengine::AsyncDataUploader& uploader,
                   std::vector<std::shared_ptr<whzcore::Texture>>& textures) {
  auto results = pool.submit_loop(size_t(0), asset.imageCount, [&](size_t index) {
    auto image = DecodeImage(asset, index);
    auto& texture = textures[index];
    texture = CreateTexture(context, image, index);
    uploader.queueTextureUploadTasks(
        {texture.get(), std::move(image), static_cast<int>(index)});
  });
  results.wait();
  results.get();
}

}  // namespace whzexample
