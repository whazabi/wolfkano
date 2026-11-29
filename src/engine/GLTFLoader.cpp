#include "GLTFLoader.h"

// The X11 None macro can conflict with fastgltf enum members.
#ifdef None
#undef None
#endif
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace whzengine {
namespace {
std::optional<fastgltf::Asset> ReadAsset(const std::filesystem::path& path) {
  auto file = fastgltf::MappedGltfFile::FromPath(path);
  if (!file) {
    std::cerr << "Failed to open glTF file " << path << ": "
              << fastgltf::getErrorName(file.error()) << '\n';
    return std::nullopt;
  }
  fastgltf::Parser parser;
  auto asset = parser.loadGltf(file.get(), path.parent_path(),
                               fastgltf::Options::LoadExternalBuffers);
  if (!asset) {
    std::cerr << "Failed to load glTF asset " << path << ": "
              << fastgltf::getErrorName(asset.error()) << '\n';
    return std::nullopt;
  }
  return std::move(asset.get());
}

std::span<const std::byte> MemoryBytes(const fastgltf::DataSource& source) {
  if (const auto* array = std::get_if<fastgltf::sources::Array>(&source))
    return {array->bytes.data(), array->bytes.size()};
  if (const auto* view = std::get_if<fastgltf::sources::ByteView>(&source))
    return view->bytes;
  return {};
}

template <class Read>
bool ReadImage(const fastgltf::Asset& asset, size_t index,
               const std::filesystem::path& directory, Read read) {
  const auto& source = asset.images.at(index).data;
  std::span<const std::byte> bytes;
  fastgltf::MappedGltfFile file;
  if (const auto* reference = std::get_if<fastgltf::sources::BufferView>(&source)) {
    const auto& view = asset.bufferViews.at(reference->bufferViewIndex);
    const auto buffer = MemoryBytes(asset.buffers.at(view.bufferIndex).data);
    if (view.byteOffset > buffer.size() ||
        view.byteLength > buffer.size() - view.byteOffset)
      return false;
    bytes = buffer.subspan(view.byteOffset, view.byteLength);
  } else if (const auto* uri = std::get_if<fastgltf::sources::URI>(&source)) {
    if (!uri->uri->isLocalPath()) return false;
    auto mapped = fastgltf::MappedGltfFile::FromPath(directory / uri->uri->fspath());
    if (!mapped || uri->fileByteOffset > mapped.get().totalSize()) return false;
    file = std::move(mapped.get());
    bytes = static_cast<std::span<std::byte>>(file).subspan(uri->fileByteOffset);
  } else {
    bytes = MemoryBytes(source);
  }
  return !bytes.empty() && bytes.size() <= size_t(std::numeric_limits<int>::max()) &&
         read(reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()));
}

DecodedImage DecodeImage(const fastgltf::Asset& asset, size_t index,
                         const std::filesystem::path& directory) {
  const auto start = std::chrono::steady_clock::now();
  DecodedImage image;
  const bool decoded =
      ReadImage(asset, index, directory, [&](const auto* data, int size) {
        auto* pixels = stbi_load_from_memory(data, size, &image.width, &image.height,
                                             nullptr, STBI_rgb_alpha);
        if (!pixels) return false;
        image.rgba8 = std::shared_ptr<const unsigned char>(pixels, stbi_image_free);
        return true;
      });
  if (!decoded) {
    std::cerr << "Could not decode glTF image " << index << "; using white fallback\n";
    image.width = image.height = 1;
    image.bytes = {255, 255, 255, 255};
  }
  image.readMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
          .count();
  return image;
}
void LoadMeshes(const fastgltf::Asset& asset, RenderScene& output) {
  const auto scene = asset.defaultScene.value();

  fastgltf::iterateSceneNodes(
      asset, scene, fastgltf::math::fmat4x4(),
      [&](const fastgltf::Node& node, const fastgltf::math::fmat4x4 matrix) {
        if (node.meshIndex.has_value()) {
          const fastgltf::Mesh& mesh = asset.meshes[node.meshIndex.value()];
          fastgltf::math::fmat4x4 meshTransform = fastgltf::getTransformMatrix(node);
          // meshTransform = fastgltf::math::transpose(meshTransform);
          std::vector<Vertex> vertices;
          std::vector<uint32_t> indices;
          int32_t material = -1;
          glm::mat4 m(1.0);
          // TODO handle difference between mat4x4 and RTS
          for (size_t i = 0; i < 4; ++i) {
            for (size_t j = 0; j < 4; ++j) {
              m[i][j] = meshTransform[i][j];
            }
          }

          for (auto&& prim : mesh.primitives) {
            const auto firstVertex = vertices.size();
            std::span<Vertex> primitiveVertices;

            if (prim.materialIndex.has_value()) {
              material = prim.materialIndex.value();
            }

            // get indices
            if (prim.indicesAccessor.has_value()) {
              auto& accessor = asset.accessors[prim.indicesAccessor.value()];

              fastgltf::iterateAccessor<std::uint32_t>(
                  asset, accessor,
                  [&](std::uint32_t index) { indices.push_back(index); });
            }
            if (const auto posIt = prim.findAttribute("POSITION");
                posIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[posIt->accessorIndex];
              vertices.resize(firstVertex + accessor.count);
              primitiveVertices = std::span(vertices).subspan(firstVertex);

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                  asset, accessor, [&](fastgltf::math::fvec3 pos, std::size_t idx) {
                    primitiveVertices[idx].position =
                        glm::vec3(pos.x(), pos.y(), pos.z());
                  });
            }

            if (const auto normIt = prim.findAttribute("NORMAL");
                normIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[normIt->accessorIndex];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                  asset, accessor, [&](fastgltf::math::fvec3 normal, std::size_t idx) {
                    primitiveVertices[idx].normal =
                        glm::vec3(normal.x(), normal.y(), normal.z());
                  });
            }

            if (const auto texIt = prim.findAttribute("TEXCOORD_0");
                texIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[texIt->accessorIndex];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
                  asset, accessor, [&](fastgltf::math::fvec2 uv, std::size_t idx) {
                    primitiveVertices[idx].texCoord = glm::vec2(uv.x(), uv.y());
                  });
            }

            if (const auto texIt = prim.findAttribute("TEXCOORD_1");
                texIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[texIt->accessorIndex];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
                  asset, accessor, [&](fastgltf::math::fvec2 uv, std::size_t idx) {
                    primitiveVertices[idx].texCoord1 = glm::vec2(uv.x(), uv.y());
                  });
            }

            if (const auto tanIt = prim.findAttribute("TANGENT");
                tanIt != prim.attributes.end()) {
              const fastgltf::Accessor& accessor = asset.accessors[tanIt->accessorIndex];

              fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec4>(
                  asset, accessor, [&](fastgltf::math::fvec4 tangent, std::size_t idx) {
                    primitiveVertices[idx].tangent =
                        glm::vec4(tangent.x(), tangent.y(), tangent.z(), tangent.w());
                  });
            }

            for (auto& vertex : primitiveVertices) {
              vertex.material = material;
              vertex.applyTransform(m);
            }
          }

          if (!indices.empty() && !vertices.empty()) {
            RenderMesh mesh;
            mesh.geometry = MakeRenderGeometry(std::move(vertices), std::move(indices));
            mesh.material = std::to_string(material);
            mesh.revision = 1;
            mesh.primId = output.meshes.size() + 1;
            output.meshes.emplace(std::to_string(output.meshes.size()), std::move(mesh));
          }
        }
      });
}

void LoadMaterials(const fastgltf::Asset& asset, RenderScene& output) {
  for (const auto& material : asset.materials) {
    SurfaceMaterial surface;
    surface.supported = true;
    surface.revision = 1;
    const auto& pbr = material.pbrData;
    surface.diffuse = {pbr.baseColorFactor.x(), pbr.baseColorFactor.y(),
                       pbr.baseColorFactor.z()};
    surface.opacity = pbr.baseColorFactor.w();
    surface.metallic = pbr.metallicFactor;
    surface.roughness = pbr.roughnessFactor;
    surface.opacityThreshold = .5f;
    auto bind = [&](int slot, const auto& textureInfo, bool srgb, int channel) {
      if (!textureInfo) return;
      const auto& texture = asset.textures.at(textureInfo->textureIndex);
      if (!texture.imageIndex) return;
      auto& binding = surface.textures[slot];
      binding.file = std::to_string(*texture.imageIndex);
      binding.connected = true;
      binding.srgb = srgb;
      binding.channel = channel;
    };
    bind(0, pbr.baseColorTexture, true, -1);
    bind(1, pbr.metallicRoughnessTexture, false, 1);
    bind(2, pbr.metallicRoughnessTexture, false, 2);
    bind(3, material.normalTexture, false, -1);
    bind(4, material.emissiveTexture, true, -1);
    bind(5, pbr.baseColorTexture, false, 3);
    if (surface.textures[3].connected) {
      surface.textures[3].scale = glm::vec4(2, 2, 2, 1);
      surface.textures[3].bias = glm::vec4(-1, -1, -1, 0);
    }
    if (surface.textures[4].connected) surface.emissive = glm::vec3(1);
    output.materials.emplace(std::to_string(output.materials.size()), std::move(surface));
  }
}

}  // namespace

std::optional<GLTFScene> GLTFLoader::loadForRendering(const std::string& filePath) {
  const auto path = std::filesystem::absolute(filePath);
  auto parsed = ReadAsset(path);
  if (!parsed) return std::nullopt;

  RenderScene scene;
  scene.sceneVersion = scene.meshVersion = scene.materialVersion = scene.lightingVersion =
      1;
  LoadMaterials(*parsed, scene);
  LoadMeshes(*parsed, scene);
  const auto asset = std::make_shared<const fastgltf::Asset>(std::move(*parsed));
  const auto directory = path.parent_path();
  ImageProvider images;
  images.concurrency = 9;  // The queue reserves one thread for uploads.
  images.decodeByFile = true;
  images.estimate = [asset, directory](const TextureBinding& binding) {
    int width = 0, height = 0;
    const bool found = ReadImage(
        *asset, std::stoul(binding.file), directory, [&](const auto* data, int size) {
          return stbi_info_from_memory(data, size, &width, &height, nullptr) != 0;
        });
    // Include the RGBA result plus room for decoder scratch storage.
    return found ? size_t(width) * height * 12 : size_t(4096);
  };
  images.decode = [asset, directory](const TextureBinding& binding, int) {
    return DecodeImage(*asset, std::stoul(binding.file), directory);
  };
  return GLTFScene{std::move(scene), std::move(images), asset->images.size()};
}

}  // namespace whzengine
