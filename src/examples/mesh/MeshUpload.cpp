#include "MeshUpload.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>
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
DecodedImage DecodeImage(const whzengine::ImageProvider& images, size_t index) {
  whzengine::TextureBinding binding;
  binding.file = std::to_string(index);
  return images.decode(binding, 0);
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

std::vector<int32_t> MeshUpload::IndirectTextureImages() const {
  // Indirect draws select the material from the vertex, including when a
  // glTF mesh contains primitives with different materials.
  std::vector<uint8_t> usedMaterials(_materials.size());
  for (const auto& draw : _draws) {
    for (const auto& vertex : draw.geometry->vertices) {
      if (vertex.material >= 0) usedMaterials.at(vertex.material) = true;
    }
  }

  std::vector<int32_t> images;
  for (size_t i = 0; i < _materials.size(); ++i) {
    const auto image = _materials[i].baseColorTextureId;
    if (usedMaterials[i] && image >= 0) images.push_back(image);
  }
  std::sort(images.begin(), images.end());
  images.erase(std::unique(images.begin(), images.end()), images.end());
  return images;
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
    VkCommandBuffer cmdBuffer, std::span<const int32_t> textureImages,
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
  auto materials = _materials;
  for (auto& material : materials) {
    const auto image =
        std::lower_bound(textureImages.begin(), textureImages.end(), material.baseColorTextureId);
    material.baseColorTextureId =
        image != textureImages.end() && *image == material.baseColorTextureId
            ? static_cast<int32_t>(image - textureImages.begin())
            : -1;
  }
  const auto materialSize = sizeof(Material) * materials.size();

  buffers.emplace_back(ctx.createBuffer(materialSize,
#if defined(VK_KHR_buffer_device_address)
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        VMA_MEMORY_USAGE_GPU_ONLY, "materials"));

  ctx.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers[2].get(),
                        materials.data(), materialSize);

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
  const size_t count = std::max(size_t{1}, asset.imageCount);
  textures.reserve(textures.size() + count);
  for (size_t index = 0; index < count; ++index) {
    const auto image = asset.imageCount > 0
                           ? DecodeImage(asset.images, index)
                           : DecodedImage{.bytes = {128, 128, 128, 255}};
    auto texture = CreateTexture(context, image, index);
    const auto pixels = image.BytePixels();
    auto staging = context.createStagingBuffer(
        pixels.size_bytes(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, std::to_string(index));
    texture->uploadAndGenMips(cmd, staging.get(), pixels.data());
    queue.disposeWhenSubmitCompletes(std::move(staging));
    textures.push_back(std::move(texture));
  }
}

IndirectTextures::IndirectTextures(const whzcore::Context& context,
                                   const whzengine::GLTFScene& asset,
                                   std::span<const int32_t> textureImages, uint32_t frameSlots,
                                   BS::thread_pool<BS::tp::pause>& workers)
    : _context(context), _textures(std::max(size_t{1}, textureImages.size())),
      _frames(frameSlots) {
  const auto& limits = context.physicalDevice().properties().properties.limits;
  // The fragment stage also declares four storage buffers, a uniform buffer and a sampler.
  if (capacity() > limits.maxPerStageDescriptorSampledImages ||
      capacity() > limits.maxDescriptorSetSampledImages ||
      uint64_t{capacity()} + 6 > limits.maxPerStageResources) {
    throw std::runtime_error("Indirect mesh requires " + std::to_string(capacity()) +
                             " sampled image slots, exceeding the Vulkan device limits");
  }

  _pending.reserve(textureImages.size());
  for (const int32_t index : textureImages) {
    auto decode = workers.submit_task([images = asset.images, index] {
      return DecodeImage(images, index);
    });
    _pending.push_back(decode.share());
  }
}

void IndirectTextures::record(VkCommandBuffer cmd, uint32_t slot,
                              const whzcore::Pipeline& pipeline, VkDescriptorSet set) {
  auto& frame = _frames.at(slot);
  frame.staging.clear();

  auto upload = [&](const DecodedImage& image, std::span<const unsigned char> pixels,
                    size_t index) {
    auto texture = CreateTexture(_context, image, index);
    auto staging = _context.createStagingBuffer(pixels.size_bytes(),
                                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "Mesh texture");
    texture->uploadAndGenMips(cmd, staging.get(), pixels.data());
    frame.staging.push_back(std::move(staging));
    ++_generation;
    return texture;
  };

  if (!_fallback) {
    DecodedImage placeholder;
    placeholder.bytes = {128, 128, 128, 255};
    _fallback = upload(placeholder, placeholder.BytePixels(), 0);
  }

  // Budget one 2048x2048 RGBA8 base level per frame. A larger image can use
  // the whole frame's streaming budget so it can still make progress.
  constexpr size_t uploadBudgetBytes = 16 * 1024 * 1024;
  size_t remainingBytes = uploadBudgetBytes;
  for (size_t i = 0; i < _pending.size() && remainingBytes > 0; ++i) {
    auto& pending = _pending[i];
    if (!pending.valid() || pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      continue;

    const auto& image = pending.get();
    const auto pixels = image.BytePixels();
    const auto bytes = pixels.size_bytes();
    if (bytes > remainingBytes && remainingBytes != uploadBudgetBytes) continue;

    _textures[i] = upload(image, pixels, i);
    pending = {};
    remainingBytes -= std::min(bytes, remainingBytes);
  }

  if (frame.generation == _generation) return;
  std::vector<VkDescriptorImageInfo> images;
  images.reserve(_textures.size());
  for (const auto& texture : _textures) {
    images.push_back({VK_NULL_HANDLE, (texture ? texture : _fallback)->vkImageView(),
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
  }
  const auto write = whzcore::Pipeline::imageDescriptorWrite(
      set, 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, images);
  pipeline.updateDescriptorSets(std::span(&write, 1));
  frame.generation = _generation;
}

}  // namespace whzexample
