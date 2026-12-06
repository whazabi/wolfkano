#include "GLTFLoader.h"

// The X11 None macro can conflict with fastgltf enum members.
#ifdef None
#undef None
#endif
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <MaterialXCore/Document.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "material/MaterialSource.h"

namespace whzengine {
namespace {
std::optional<fastgltf::Asset> ReadAsset(const std::filesystem::path& path) {
  auto file = fastgltf::MappedGltfFile::FromPath(path);
  if (!file) {
    std::cerr << "Failed to open glTF file " << path << ": "
              << fastgltf::getErrorName(file.error()) << '\n';
    return std::nullopt;
  }
  // The material extensions the gltf_pbr documents carry (GltfMaterialDocument).
  using fastgltf::Extensions;
  fastgltf::Parser parser(
      Extensions::KHR_texture_transform | Extensions::KHR_materials_clearcoat |
      Extensions::KHR_materials_emissive_strength | Extensions::KHR_materials_ior |
      Extensions::KHR_materials_sheen | Extensions::KHR_materials_specular |
      Extensions::KHR_materials_transmission | Extensions::KHR_materials_volume);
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

namespace mx = MaterialX;

// A glTF material as a MaterialX gltf_pbr graph over gltf_colorimage,
// gltf_image and gltf_normalmap nodes. Files are image indices, which the
// loader's ImageProvider decodes. Extension textures (clearcoat, sheen,
// specular, transmission) are not converted; their factors are.
class GltfMaterialDocument {
 public:
  explicit GltfMaterialDocument(const fastgltf::Asset& asset) : _asset(asset) {}

  std::shared_ptr<const material::MaterialSource> Build(const fastgltf::Material& material) {
    _document = mx::createDocument();
    _document->setColorSpace("lin_rec709");
    _count = 0;
    const auto& pbr = material.pbrData;
    auto shader = _document->addNode("gltf_pbr", "surface", "surfaceshader");
    const auto& base = pbr.baseColorFactor;
    if (auto image = Image(pbr.baseColorTexture, "gltf_colorimage", "multioutput", true)) {
      image->setInputValue("color", mx::Color4(base.x(), base.y(), base.z(), base.w()));
      Connect(shader, "base_color", "color3", image, "outcolor");
      Connect(shader, "alpha", "float", image, "outa");
    } else {
      shader->setInputValue("base_color", mx::Color3(base.x(), base.y(), base.z()));
      shader->setInputValue("alpha", float(base.w()));
    }
    if (auto image = Image(pbr.metallicRoughnessTexture, "gltf_image", "vector3", false)) {
      auto channels = _document->addNode("separate3", Name(), "multioutput");
      Connect(channels, "in", "vector3", image);
      Connect(shader, "metallic", "float", Scale(channels, "outz", pbr.metallicFactor));
      Connect(shader, "roughness", "float", Scale(channels, "outy", pbr.roughnessFactor));
    } else {
      shader->setInputValue("metallic", float(pbr.metallicFactor));
      shader->setInputValue("roughness", float(pbr.roughnessFactor));
    }
    if (auto image = Image(material.normalTexture, "gltf_normalmap", "vector3", false))
      Connect(shader, "normal", "vector3", image);
    if (auto image = Image(material.occlusionTexture, "gltf_image", "vector3", false)) {
      auto channels = _document->addNode("separate3", Name(), "multioutput");
      Connect(channels, "in", "vector3", image);
      Connect(shader, "occlusion", "float", channels, "outx");
    }
    const auto& emissive = material.emissiveFactor;
    const mx::Color3 emissiveFactor(emissive.x(), emissive.y(), emissive.z());
    if (auto image = Image(material.emissiveTexture, "gltf_image", "color3", true)) {
      auto scaled = _document->addNode("multiply", Name(), "color3");
      Connect(scaled, "in1", "color3", image);
      scaled->setInputValue("in2", emissiveFactor);
      Connect(shader, "emissive", "color3", scaled);
    } else {
      shader->setInputValue("emissive", emissiveFactor);
    }
    shader->setInputValue("emissive_strength", float(material.emissiveStrength));
    shader->setInputValue("ior", float(material.ior));
    shader->setInputValue("alpha_mode", int(material.alphaMode));  // OPAQUE, MASK, BLEND
    shader->setInputValue("alpha_cutoff", float(material.alphaCutoff));
    if (const auto& coat = material.clearcoat) {
      shader->setInputValue("clearcoat", float(coat->clearcoatFactor));
      shader->setInputValue("clearcoat_roughness", float(coat->clearcoatRoughnessFactor));
    }
    if (const auto& sheen = material.sheen) {
      const auto& color = sheen->sheenColorFactor;
      shader->setInputValue("sheen_color", mx::Color3(color.x(), color.y(), color.z()));
      shader->setInputValue("sheen_roughness", float(sheen->sheenRoughnessFactor));
    }
    if (const auto& specular = material.specular) {
      const auto& color = specular->specularColorFactor;
      shader->setInputValue("specular", float(specular->specularFactor));
      shader->setInputValue("specular_color", mx::Color3(color.x(), color.y(), color.z()));
    }
    if (const auto& transmission = material.transmission)
      shader->setInputValue("transmission", float(transmission->transmissionFactor));
    if (const auto& volume = material.volume)
      shader->setInputValue("thickness", float(volume->thicknessFactor));
    auto output = _document->addMaterialNode("material", shader);
    auto source = std::make_shared<material::MaterialSource>();
    source->document = _document;
    source->element = output->getName();
    return source;
  }

 private:
  std::string Name() { return "n" + std::to_string(_count++); }
  static void Connect(const mx::NodePtr& node, const std::string& input, const std::string& type,
                      const mx::NodePtr& upstream, const std::string& output = {}) {
    auto in = node->addInput(input, type);
    in->setConnectedNode(upstream);
    if (!output.empty()) in->setOutputString(output);
  }
  // upstream.output × factor (float).
  mx::NodePtr Scale(const mx::NodePtr& upstream, const std::string& output, float factor) {
    auto node = _document->addNode("multiply", Name(), "float");
    Connect(node, "in1", "float", upstream, output);
    node->setInputValue("in2", factor);
    return node;
  }
  template <class Info>
  mx::NodePtr Image(const Info& info, const std::string& category, const std::string& type,
                    bool srgb) {
    if (!info) return nullptr;
    const auto& texture = _asset.textures.at(info->textureIndex);
    if (!texture.imageIndex) return nullptr;
    auto node = _document->addNode(category, Name(), type);
    auto file = node->addInput("file", "filename");
    file->setValueString(std::to_string(*texture.imageIndex));
    if (srgb) file->setColorSpace("srgb_texture");
    if (texture.samplerIndex) {
      const auto& sampler = _asset.samplers.at(*texture.samplerIndex);
      auto address = [](fastgltf::Wrap wrap) {
        return wrap == fastgltf::Wrap::ClampToEdge      ? "clamp"
               : wrap == fastgltf::Wrap::MirroredRepeat ? "mirror"
                                                        : "periodic";
      };
      node->setInputValue("uaddressmode", std::string(address(sampler.wrapS)));
      node->setInputValue("vaddressmode", std::string(address(sampler.wrapT)));
      if (sampler.magFilter == fastgltf::Filter::Nearest)
        node->setInputValue("filtertype", std::string("closest"));
    }
    size_t set = info->texCoordIndex;
    if (const auto& transform = info->transform) {
      if (transform->texCoordIndex) set = *transform->texCoordIndex;
      node->setInputValue("offset", mx::Vector2(transform->uvOffset.x(), transform->uvOffset.y()));
      node->setInputValue("scale", mx::Vector2(transform->uvScale.x(), transform->uvScale.y()));
      node->setInputValue("rotate", float(transform->rotation * 180 / 3.14159265358979));
    }
    if (set) {
      auto coordinates = _document->addNode("texcoord", Name(), "vector2");
      coordinates->setInputValue("index", int(set));
      Connect(node, "texcoord", "vector2", coordinates);
    }
    return node;
  }

  const fastgltf::Asset& _asset;
  mx::DocumentPtr _document;
  int _count = 0;
};

void LoadMaterials(const fastgltf::Asset& asset, RenderScene& output) {
  GltfMaterialDocument documents(asset);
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
    surface.mtlx = documents.Build(material);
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
