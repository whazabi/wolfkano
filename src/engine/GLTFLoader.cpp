#include "GLTFLoader.h"

#include <meshoptimizer.h>

#include <filesystem>
#include <string>
#include <vector>

#include "Model.h"
#include "core/Buffer.h"
#include "core/Context.h"
#include "core/Sampler.h"
#include "core/Texture.h"
#include "core/Utils.h"

namespace whzengine {
void GLTFLoader::convertModel2SingleBuffer(
    const whzcore::Context& ctx, whzcore::CommandQueueManager& queueMgr,
    VkCommandBuffer cmdBuffer, const Model& model,
    std::vector<std::shared_ptr<whzcore::Buffer>>& buffers,
    std::vector<std::shared_ptr<whzcore::Sampler>>& samplers) {
  // Vertex Buffer
  buffers.emplace_back(ctx.createBuffer(model.verticesSize,
#if defined(VK_KHR_buffer_device_address)
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        VMA_MEMORY_USAGE_GPU_ONLY, "vertex"));

  // Index buffer
  buffers.emplace_back(ctx.createBuffer(
      model.indicesSize,
#if defined(VK_KHR_buffer_device_address)
      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
          VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
      VMA_MEMORY_USAGE_GPU_ONLY, "index"));

  uint32_t currentVertexStartingIndex = 0;
  uint32_t currentIndexStartingIndex = 0;
  uint32_t firstIndex = 0;
  uint32_t firstInstance = 0;
  std::vector<IndirectDrawAndMeshData> indirectDrawData;
  indirectDrawData.reserve(model.meshes.size());
  for (uint32_t meshId = 0; const auto& mesh : model.meshes) {
    size_t verticesSize = sizeof(Vertex) * mesh.vertices.size();
    ctx.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers[0].get(),
                          reinterpret_cast<const void*>(mesh.vertices.data()),
                          verticesSize, currentVertexStartingIndex);
    currentVertexStartingIndex += verticesSize;

    const auto indicesSize = sizeof(uint32_t) * mesh.indices.size();
    ctx.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers[1].get(),
                          reinterpret_cast<const void*>(mesh.indices.data()), indicesSize,
                          currentIndexStartingIndex);
    currentIndexStartingIndex += indicesSize;

    indirectDrawData.emplace_back(IndirectDrawAndMeshData{
        .command =
            {
                .indexCount = static_cast<uint32_t>(mesh.indices.size()),
                .instanceCount = 1,
                .firstIndex = firstIndex,
                .vertexOffset = static_cast<int>(firstInstance),
                .firstInstance = 0,
            },
        .meshIndex = static_cast<uint32_t>(meshId),
        .materialIndex = static_cast<uint32_t>(mesh.material),
    });

    firstIndex += mesh.indices.size();
    firstInstance += mesh.vertices.size();

    ++meshId;
  }

  // Material buffer
  const auto materialSize = sizeof(Material) * model.materials.size();

  buffers.emplace_back(ctx.createBuffer(materialSize,
#if defined(VK_KHR_buffer_device_address)
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        VMA_MEMORY_USAGE_GPU_ONLY, "materials"));

  ctx.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers[2].get(),
                        reinterpret_cast<const void*>(model.materials.data()),
                        materialSize);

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
void GLTFLoader::convertModel2SingleBufferOptimized(
    const whzcore::Context& context, whzcore::CommandQueueManager& queueMgr,
    VkCommandBuffer cmdBuffer, const Model& model,
    std::vector<std::shared_ptr<whzcore::Buffer>>& buffers,
    std::vector<std::shared_ptr<whzcore::Texture>>& textures,
    std::vector<std::shared_ptr<whzcore::Sampler>>& samplers) {
  std::vector<std::pair<size_t, size_t>> indexOffsets;
  indexOffsets.reserve(model.meshes.size());
  std::vector<Vertex> vertexData;
  for (auto& mesh : model.meshes) {
    for (auto& index : mesh.indices) {
      vertexData.emplace_back(mesh.vertices[index]);
    }

    const size_t newOffset =
        indexOffsets.empty() ? 0 : indexOffsets.back().first + indexOffsets.back().second;
    indexOffsets.push_back(std::make_pair(newOffset, mesh.indices.size()));
  }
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
  const auto materialSize = sizeof(Material) * model.materials.size();
  buffers.emplace_back(context.createBuffer(materialSize,
#if defined(VK_KHR_buffer_device_address)
                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                            VMA_MEMORY_USAGE_GPU_ONLY, "materials"));

  // Upload materials
  context.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers.back().get(),
                            reinterpret_cast<const void*>(model.materials.data()),
                            materialSize);

  // Textures
  for (size_t textureIndex = 0; const auto& texture : model.textures) {
    textures.emplace_back(context.createTexture(
        VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VkExtent3D{
            .width = static_cast<uint32_t>(texture->width),
            .height = static_cast<uint32_t>(texture->height),
            .depth = 1u,
        },
        1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, VK_SAMPLE_COUNT_1_BIT,
        std::to_string(textureIndex)));

    // Upload texture
    auto uploadStagingBuffer = context.createStagingBuffer(
        textures.back()->vkDeviceSize(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        std::to_string(textureIndex));

    textures.back()->uploadAndGenMips(cmdBuffer, uploadStagingBuffer.get(),
                                      texture->data);

    queueMgr.disposeWhenSubmitCompletes(std::move(uploadStagingBuffer));

    ++textureIndex;
  }
}

void GLTFLoader::convert1MeshPerBuffer(
    const whzcore::Context& context, whzcore::CommandQueueManager& queueMgr,
    VkCommandBuffer cmdBuffer, const Model& model,
    std::vector<std::shared_ptr<whzcore::Buffer>>& buffers,
    std::vector<std::shared_ptr<whzcore::Texture>>& textures,
    std::vector<std::shared_ptr<whzcore::Sampler>>& samplers) {
  convert1MeshPerBuffer(context, queueMgr, cmdBuffer, model, buffers, samplers);

  for (uint32_t textureId = 0; const auto& texture : model.textures) {
    textures.emplace_back(context.createTexture(
        VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 0,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VkExtent3D{
            .width = static_cast<uint32_t>(texture->width),
            .height = static_cast<uint32_t>(texture->height),
            .depth = 1u,
        },
        1, 1, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, VK_SAMPLE_COUNT_1_BIT,
        std::to_string(textureId)));

    // Upload texture
    auto textureStagingBuffer = context.createStagingBuffer(
        textures.back()->vkDeviceSize(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        std::to_string(textureId));

    textures.back()->uploadAndGenMips(cmdBuffer, textureStagingBuffer.get(),
                                      texture->data);

    queueMgr.disposeWhenSubmitCompletes(std::move(textureStagingBuffer));

    ++textureId;
  }
}

void GLTFLoader::convert1MeshPerBuffer(
    const whzcore::Context& context, whzcore::CommandQueueManager& queueMgr,
    VkCommandBuffer cmdBuffer, const Model& model,
    std::vector<std::shared_ptr<whzcore::Buffer>>& buffers,
    std::vector<std::shared_ptr<whzcore::Sampler>>& samplers) {
  for (uint32_t meshId = 0; const auto& mesh : model.meshes) {
    const auto verticesSize = sizeof(Vertex) * mesh.vertices.size();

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
    context.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers.back().get(),
                              reinterpret_cast<const void*>(mesh.vertices.data()),
                              verticesSize);

    // Index buffer
    const auto indicesSize = sizeof(uint32_t) * mesh.indices.size();
    buffers.emplace_back(context.createBuffer(
        indicesSize,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
#if defined(VK_KHR_buffer_device_address)
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
#endif
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_MEMORY_USAGE_GPU_ONLY, "Mesh " + std::to_string(meshId) + " index buffer"));

    // Upload indices
    context.uploadToGPUBuffer(queueMgr, cmdBuffer, buffers.back().get(),
                              reinterpret_cast<const void*>(mesh.indices.data()),
                              indicesSize);

    ++meshId;
  }

  // Material buffer
  const auto materialSize = sizeof(Material) * model.materials.size();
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
                              reinterpret_cast<const void*>(model.materials.data()),
                              materialSize);
  }
}

void GLTFLoader::loadMeshes(const fastgltf::Asset& asset, Model& model) {
  auto scene = asset.defaultScene.value();

  uint32_t firstIndex = 0;
  uint32_t vertexOffset = 0;

  fastgltf::iterateSceneNodes(
      asset, scene, fastgltf::math::fmat4x4(),
      [&](const fastgltf::Node& node, const fastgltf::math::fmat4x4 matrix) {
        if (node.meshIndex.has_value()) {
          const fastgltf::Mesh& mesh = asset.meshes[node.meshIndex.value()];
          fastgltf::math::fmat4x4 meshTransform = fastgltf::getTransformMatrix(node);
          // meshTransform = fastgltf::math::transpose(meshTransform);
          Mesh currentMesh;
          glm::mat4 m(1.0);
          // TODO handle difference between mat4x4 and RTS
          for (size_t i = 0; i < 4; ++i) {
            for (size_t j = 0; j < 4; ++j) {
              m[i][j] = meshTransform[i][j];
            }
          }

          for (auto&& prim : mesh.primitives) {
            std::vector<Vertex> vertices;

            if (prim.materialIndex.has_value()) {
              currentMesh.material = prim.materialIndex.value();
            }

            // get indices
            if (prim.indicesAccessor.has_value()) {
              auto& accessor = asset.accessors[prim.indicesAccessor.value()];

              fastgltf::iterateAccessor<std::uint32_t>(
                  asset, accessor,
                  [&](std::uint32_t index) { currentMesh.indices.push_back(index); });
            }
            if (const auto* posIt = prim.findAttribute("POSITION");
                posIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[posIt->accessorIndex];
              vertices.resize(accessor.count);

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                  asset, accessor, [&](fastgltf::math::fvec3 pos, std::size_t idx) {
                    vertices[idx].position = glm::vec3(pos.x(), pos.y(), pos.z());
                  });
            }

            if (const auto* normIt = prim.findAttribute("NORMAL");
                normIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[normIt->accessorIndex];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                  asset, accessor, [&](fastgltf::math::fvec3 normal, std::size_t idx) {
                    vertices[idx].normal = glm::vec3(normal.x(), normal.y(), normal.z());
                  });
            }

            if (const auto* texIt = prim.findAttribute("TEXCOORD_0");
                texIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[texIt->accessorIndex];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
                  asset, accessor, [&](fastgltf::math::fvec2 uv, std::size_t idx) {
                    vertices[idx].texCoord = glm::vec2(uv.x(), uv.y());
                  });
            }

            if (const auto* texIt = prim.findAttribute("TEXCOORD_1");
                texIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[texIt->accessorIndex];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
                  asset, accessor, [&](fastgltf::math::fvec2 uv, std::size_t idx) {
                    vertices[idx].texCoord1 = glm::vec2(uv.x(), uv.y());
                  });
            }

            if (const auto* tanIt = prim.findAttribute("TANGENT");
                tanIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[tanIt->accessorIndex];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec4>(
                  asset, accessor, [&](fastgltf::math::fvec4 tangent, std::size_t idx) {
                    vertices[idx].tangent =
                        glm::vec4(tangent.x(), tangent.y(), tangent.z(), tangent.w());
                  });
            }

            for (auto& vertex : vertices) {
              vertex.material = currentMesh.material;
              vertex.applyTransform(m);

              currentMesh.vertices.emplace_back(vertex);

              // Update bounding box
              if (vertex.position.x < currentMesh.minAABB.x) {
                currentMesh.minAABB.x = vertex.position.x;
              }
              if (vertex.position.y < currentMesh.minAABB.y) {
                currentMesh.minAABB.y = vertex.position.y;
              }
              if (vertex.position.z < currentMesh.minAABB.z) {
                currentMesh.minAABB.z = vertex.position.z;
              }
              if (vertex.position.x > currentMesh.maxAABB.x) {
                currentMesh.maxAABB.x = vertex.position.x;
              }
              if (vertex.position.y > currentMesh.maxAABB.y) {
                currentMesh.maxAABB.y = vertex.position.y;
              }
              if (vertex.position.z > currentMesh.maxAABB.z) {
                currentMesh.maxAABB.z = vertex.position.z;
              }
            }
          }

          if (!currentMesh.indices.empty() && !currentMesh.vertices.empty()) {
            IndirectDrawAndMeshData indirectDrawData{
                .command =
                    {
                        .indexCount = static_cast<uint32_t>(currentMesh.indices.size()),
                        .instanceCount = 1,
                        .firstIndex = firstIndex,
                        .vertexOffset = static_cast<int32_t>(vertexOffset),
                        .firstInstance = 0,
                    },
                .meshIndex = static_cast<uint32_t>(model.meshes.size()),
                .materialIndex = static_cast<uint32_t>(currentMesh.material),
            };

            firstIndex += currentMesh.indices.size();
            vertexOffset += currentMesh.vertices.size();

            currentMesh.extents = (currentMesh.maxAABB - currentMesh.minAABB) * 0.5f;
            currentMesh.center = currentMesh.minAABB + currentMesh.extents;
            model.meshes.emplace_back(std::move(currentMesh));
            model.indirectDrawDataSet.emplace_back(std::move(indirectDrawData));
            model.verticesSize += sizeof(Vertex) * model.meshes.back().vertices.size();
            model.indicesSize += sizeof(uint32_t) * model.meshes.back().indices.size();
          }
        }
      });
}

void GLTFLoader::loadImages(const fastgltf::Asset& asset, Model& model) {
  for (const auto& image : asset.images) {
    std::vector<uint8_t> data;
    std::visit(fastgltf::visitor{
                   [](auto& arg) {},
                   [&](const fastgltf::sources::BufferView& view) {
                     auto& bufferView = asset.bufferViews[view.bufferViewIndex];
                     auto& buffer = asset.buffers[bufferView.bufferIndex];
                     std::visit(
                         fastgltf::visitor{
                             [](auto arg) {},
                             [&](const fastgltf::sources::Array& vector) {
                               data.resize(bufferView.byteLength);
                               const std::byte* bytePtr =
                                   vector.bytes.data() + bufferView.byteOffset;
                               std::transform(
                                   bytePtr, bytePtr + bufferView.byteLength, data.begin(),
                                   [](std::byte b) { return static_cast<uint8_t>(b); });
                             }},
                         buffer.data);
                   }},
               image.data);
    model.textures.emplace_back(std::move(std::make_unique<stbTexture>(data)));
  }
}

template <BS::opt_t Options>
void GLTFLoader::loadImages(const fastgltf::Asset& asset, Model& model,
                            BS::thread_pool<Options>& pool,
                            std::function<void(int, int)> callback) {
  std::vector<std::future<int>> results;
  model.textures.resize(asset.images.size());
  std::cout << "BLUBBimgs: " << asset.images.size() << "\n";
  for (int i = 0; const auto& image : asset.images) {
    std::cout << "BLUBB: loading image " << i << "\n";
    results.emplace_back(pool.submit_task([&, image, i]() {
      std::vector<uint8_t> data;
      std::cout << "BLUBBload " << i << "\n";
      std::visit(fastgltf::visitor{
                     [](auto& arg) {},
                     [&](const fastgltf::sources::BufferView& view) {
                       auto& bufferView = asset.bufferViews[view.bufferViewIndex];
                       auto& buffer = asset.buffers[bufferView.bufferIndex];
                       std::visit(fastgltf::visitor{
                                      [](auto arg) {},
                                      [&](const fastgltf::sources::Array& vector) {
                                        data.resize(bufferView.byteLength);
                                        const std::byte* bytePtr =
                                            vector.bytes.data() + bufferView.byteOffset;
                                        std::transform(bytePtr,
                                                       bytePtr + bufferView.byteLength,
                                                       data.begin(), [](std::byte b) {
                                                         return static_cast<uint8_t>(b);
                                                       });
                                      }},
                                  buffer.data);
                     }},
                 image.data);
      std::cout << "BLUBBload++ " << i << "\n";
      model.textures[i] = std::move(std::make_unique<stbTexture>(data));
      std::cout << "BLUBB: loaded image " << i << "\n";
      callback(i, 0 /*TODO: model id, but for now only one model loadable*/);

      return i;
    }));
    ++i;
  }
}

void GLTFLoader::loadMaterials(const fastgltf::Asset& asset, Model& model) {
  for (const auto& material : asset.materials) {
    Material currentMat;

    // Handle base color texture
    if (material.pbrData.baseColorTexture.has_value()) {
      currentMat.baseColorTextureId = material.pbrData.baseColorTexture->textureIndex;
    }

    // Handle metallic roughness texture
    if (material.pbrData.metallicRoughnessTexture.has_value()) {
      currentMat.metallicRoughnessTextureId =
          material.pbrData.metallicRoughnessTexture->textureIndex;
    }

    // Handle normal texture
    if (material.normalTexture.has_value()) {
      currentMat.normalTextureId = material.normalTexture->textureIndex;
    }

    // Handle emissive texture
    if (material.emissiveTexture.has_value()) {
      currentMat.emissiveTextureId = material.emissiveTexture->textureIndex;
    }
    currentMat.baseColorSamplerId = 0;
    currentMat.baseColor = glm::vec4(
        material.pbrData.baseColorFactor.x(), material.pbrData.baseColorFactor.y(),
        material.pbrData.baseColorFactor.z(), material.pbrData.baseColorFactor.w());
    currentMat.metallicFactor = material.pbrData.metallicFactor;
    currentMat.roughnessFactor = material.pbrData.roughnessFactor;

    model.materials.emplace_back(std::move(currentMat));
  }
}

std::shared_ptr<Model> GLTFLoader::load(const std::string& filePath) {
  std::shared_ptr<Model> model = std::make_shared<Model>();

  std::filesystem::path modelPath(filePath);
  if (!modelPath.is_absolute()) {
    modelPath = std::filesystem::current_path() / modelPath;
  }
  fastgltf::Parser parser;

  auto gltfFile = fastgltf::MappedGltfFile::FromPath(modelPath);
  if (!bool(gltfFile)) {
    std::cerr << "Failed to open GLTF file: " << fastgltf::getErrorName(gltfFile.error())
              << modelPath << std::endl;
    return nullptr;
  }

  constexpr auto loadOptions = fastgltf::Options::DontRequireValidAssetMember;
  auto asset = parser.loadGltf(gltfFile.get(), modelPath.parent_path(), loadOptions);
  if (!asset) {
    std::cerr << "Failed to load GLTF asset: " << fastgltf::getErrorName(asset.error())
              << std::endl;
    return nullptr;
  }

  loadMeshes(asset.get(), *model.get());

  loadImages(asset.get(), *model.get());

  loadMaterials(asset.get(), *model.get());

  return model;
}

template <BS::opt_t Options>
std::shared_ptr<Model> GLTFLoader::load(const std::string& filePath,
                                        BS::thread_pool<Options>& pool,
                                        std::function<void(int, int)> callback) {
  std::shared_ptr<Model> model = std::make_shared<Model>();

  std::filesystem::path modelPath(filePath);
  if (!modelPath.is_absolute()) {
    modelPath = std::filesystem::current_path() / modelPath;
  }
  auto parser = std::make_shared<fastgltf::Parser>();

  auto gltfFile = fastgltf::MappedGltfFile::FromPath(modelPath);
  if (!bool(gltfFile)) {
    std::cerr << "Failed to open GLTF file: " << fastgltf::getErrorName(gltfFile.error())
              << modelPath << std::endl;
    return nullptr;
  }

  constexpr auto loadOptions = fastgltf::Options::DontRequireValidAssetMember;
  auto asset_result =
      parser->loadGltf(gltfFile.get(), modelPath.parent_path(), loadOptions);
  if (!asset_result) {
    std::cerr << "Failed to load GLTF asset: "
              << fastgltf::getErrorName(asset_result.error()) << std::endl;
    return nullptr;
  }

  auto asset = std::make_shared<fastgltf::Asset>(std::move(asset_result.get()));

  loadMeshes(*asset.get(), *model.get());

  model->textures.resize(asset->images.size());
  _results = pool.submit_loop(
      0, model->textures.size(), [&model, &asset, callback](const size_t i) {
        std::cout << "BLUBBLoading texture " << i << " of " << model->textures.size()
                  << std::endl;
        std::vector<uint8_t> data;
        std::visit(fastgltf::visitor{
                       [](auto& arg) {},
                       [&](const fastgltf::sources::BufferView& view) {
                         auto& bufferView = asset->bufferViews[view.bufferViewIndex];
                         auto& buffer = asset->buffers[bufferView.bufferIndex];
                         std::visit(fastgltf::visitor{
                                        [](auto& arg) {},
                                        [&](const fastgltf::sources::Array& vector) {
                                          data.resize(bufferView.byteLength);
                                          const std::byte* bytePtr =
                                              vector.bytes.data() + bufferView.byteOffset;
                                          std::transform(bytePtr,
                                                         bytePtr + bufferView.byteLength,
                                                         data.begin(), [](std::byte b) {
                                                           return static_cast<uint8_t>(b);
                                                         });
                                        }},
                                    buffer.data);
                       }},
                   asset->images[i].data);
        model->textures[i] = std::move(std::make_unique<stbTexture>(data));
        callback(i, 0);
        return i;
      });

  loadMaterials(*asset.get(), *model.get());

  return model;
}

// Explicit instantiation for pause template
template std::shared_ptr<Model> GLTFLoader::load<BS::tp::pause>(
    const std::string&, BS::thread_pool<BS::tp::pause>&, std::function<void(int, int)>);
template void GLTFLoader::loadImages<BS::tp::pause>(const fastgltf::Asset&, Model&,
                                                    BS::thread_pool<BS::tp::pause>&,
                                                    std::function<void(int, int)>);

}  // namespace whzengine