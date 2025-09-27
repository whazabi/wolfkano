#include "GLTFLoader.h"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>
#include <filesystem>
#include <string>
#include <vector>

#include "Model.h"

namespace whzengine {

void GLTFLoader::loadMeshes(const fastgltf::Asset& asset, Model& model) {
  auto scene = asset.defaultScene.value();

  uint32_t firstIndex = 0;
  uint32_t vertexOffset = 0;

  fastgltf::iterateSceneNodes(
      asset, scene, fastgltf::math::fmat4x4(),
      [&](fastgltf::Node& node, fastgltf::math::fmat4x4 matrix) {
        if (node.meshIndex.has_value()) {
          const fastgltf::Mesh& mesh = asset.meshes[node.meshIndex.value()];
          fastgltf::math::fmat4x4 meshTransform = fastgltf::getTransformMatrix(node);

          Mesh currentMesh;
          glm::mat4 m(1.0);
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
              auto& accessor = asset->accessors[prim.indicesAccessor.value()];

              fastgltf::iterateAccessor<std::uint32_t>(
                  asset.get(), accessor,
                  [&](std::uint32_t index) { currentMesh.indices.push_back(index); });
            }

            if (prim.findAttribute("POSITION") != prim.attributes.end()) {
              fastgltf::Accessor& accessor =
                  asset->accessors[prim.attributes.at("POSITION")];
              vertices.resize(accessor.count());

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                  asset.get(), accessor, [&](fastgltf::math::fvec3 pos, std::size_t idx) {
                    vertices[idx].position = glm::vec3(pos.x(), pos.y(), pos.z());
                  });
            }

            if (prim.findAttribute("NORMAL") != prim.attributes.end()) {
              fastgltf::Accessor& accessor =
                  asset->accessors[prim.attributes.at("NORMAL")];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                  asset.get(), accessor,
                  [&](fastgltf::math::fvec3 normal, std::size_t idx) {
                    vertices[idx].normal = glm::vec3(normal.x(), normal.y(), normal.z());
                  });
            }

            // TODO: handle multiple texture coordinates - not supported by current Vertex
            // implementation
            if (prim.findAttribute("TEXCOORD_0") != prim.attributes.end()) {
              fastgltf::Accessor& accessor =
                  asset->accessors[prim.attributes.at("TEXCOORD_0")];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
                  asset.get(), accessor, [&](fastgltf::math::fvec2 uv, std::size_t idx) {
                    vertices[idx].texCoord = glm::vec2(uv.x(), uv.y());
                  });
            }

            if (prim.findAttribute("TANGENT") != prim.attributes.end()) {
              fastgltf::Accessor& accessor =
                  asset->accessors[prim.attributes.at("TANGENT")];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec4>(
                  asset.get(), accessor,
                  [&](fastgltf::math::fvec4 tangent, std::size_t idx) {
                    vertices[idx].tangent =
                        glm::vec4(tangent.x(), tangent.y(), tangent.z(), tangent.w());
                  });
            }

            for (const auto& vertex : vertices) {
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
                .indexCount = static_cast<uint32_t>(currentMesh.indices.size()),
                .instanceCount = 1,
                .firstIndex = firstIndex,
                .vertexOffset = vertexOffset,
                .firstInstance = 0,
                .meshId = static_cast<uint32_t>(model->meshes.size()),
                .materialIndex = static_cast<int>(currentMesh.material),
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
  for (const auto& image : asset->images) {
    uint8_t* data = nullptr;
    std::visit(fastgltf::visitor{
                   [](auto& arg) {},
                   [&](fastgltf::sources::URI& filePath) {
                     int width, height, numChannels;
                     const std::string path(filePath.uri.path().begin(),
                                            filePath.uri.path().end());
                     data = std::reinterpret_cast<uint8_t*>(
                         stbi_load(path.c_str(), &width, &height, &numChannels, 4));
                   },
                   [&](fastgltf::sources::BufferView& view) {
                     auto& bufferView = asset.bufferViews[view.bufferViewIndex];
                     auto& buffer = asset.buffers[bufferView.bufferIndex];
                     std::visit(
                         fastgltf::visitor{
                             [](auto arg) {},
                             [&](fastgltf::sources::Array& vector) {
                               int width, height, numChannels;
                               data = reinterpret_cast<uint8_t*>(stbi_load_from_memory(
                                   reinterpret_cast<const stbi_uc*>(
                                       vector.data.data() + bufferView.byteOffset),
                                   static_cast<int>(bufferView.byteLength), &width,
                                   &height, &numChannels, 4));
                             }},
                         buffer.data);
                   }},
               image.data);
    model.textures.emplace_back(std::move(std::make_unique<Texture>(data)));
  }
}

void GLTFLoader::loadMaterials(const fastgltf::Asset& asset, Model& model) {
  for (const auto& material : asset.materials) {
    Material currentMat;

    auto data = {
        std::pair(&material.pbrData.baseColorTexture.textureIndex,
                  &currentMat.baseColorTextureId),
        std::pair(&material.pbrData.metallicRoughnessTexture.textureIndex,
                  &currentMat.metallicRoughnessTextureId),
        std::pair(&material.normalTexture.textureId, &currentMat.normalTextureId),
        std::pair(&material.emissiveTexture.textureId, &currentMat.emissiveTextureId)};

    for (auto& d : data) {
      if (*d.first != "") {
        *(d.second) = std::stoi(*d.first);
      }
    }

    currentMat.baseColorSamplerId = 0;
    currentMat.baseColor =
        glm::vec4{material.pbrData.baseColorFactor.r, material.pbrData.baseColorFactor.g,
                  material.pbrData.baseColorFactor.b, material.pbrData.baseColorFactor.a};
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

  auto data = fastgltf::GltfDataBuffer::FromPath(modelPath);
  if (data.error() != fastgltf::Error::None) {
    std::cout << "Failed to load GLTF data: " << fastgltf::getErrorName(data.error())
              << std::endl;
    return nullptr;
  }

  auto loadOptions = fastgltf::Options::None;
  auto asset = parser.loadGltf(data.get(), modelPath.parent_path(), loadOptions);
  if (asset.error() != fastgltf::Error::None) {
    std::cout << "Failed to load GLTF asset: " << fastgltf::getErrorName(asset.error())
              << std::endl;
    return nullptr;
  }

  loadMeshes(asset.get(), *model.get());

  loadImages(asset.get(), *model.get());

  loadMaterials(asset.get(), *model.get());

  return model;
}

}  // namespace whzengine