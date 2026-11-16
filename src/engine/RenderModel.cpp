#include "RenderModel.h"

#include <cstring>
namespace whzengine {
RenderScene MakeRenderScene(const std::shared_ptr<Model>& model) {
  RenderScene scene;
  scene.sceneVersion = scene.meshVersion = scene.materialVersion = scene.lightingVersion =
      1;
  for (size_t i = 0; i < model->materials.size(); ++i) {
    const auto& m = model->materials[i];
    SurfaceMaterial out;
    out.supported = true;
    out.revision = 1;
    out.diffuse = glm::vec3(m.baseColor);
    out.opacity = m.baseColor.a;
    out.metallic = m.metallicFactor;
    out.roughness = m.roughnessFactor;
    out.opacityThreshold = .5f;
    auto bind = [&](int slot, int texture, bool srgb, int channel) {
      if (texture < 0) return;
      auto& t = out.textures[slot];
      t.file = std::to_string(texture);
      t.connected = true;
      t.srgb = srgb;
      t.channel = channel;
    };
    bind(0, m.baseColorTextureId, true, -1);
    bind(1, m.metallicRoughnessTextureId, false, 1);
    bind(2, m.metallicRoughnessTextureId, false, 2);
    bind(3, m.normalTextureId, false, -1);
    bind(4, m.emissiveTextureId, true, -1);
    bind(5, m.baseColorTextureId, false, 3);
    if (m.normalTextureId >= 0) {
      out.textures[3].scale = glm::vec4(2, 2, 2, 1);
      out.textures[3].bias = glm::vec4(-1, -1, -1, 0);
    }
    if (m.emissiveTextureId >= 0) out.emissive = glm::vec3(1);
    scene.materials[std::to_string(i)] = out;
  }
  struct Storage {
    std::vector<glm::vec3> positions, normals;
    std::vector<glm::vec4> tangents;
    std::vector<glm::vec2> uv;
    std::vector<uint32_t> indices;
  };
  for (size_t i = 0; i < model->meshes.size(); ++i) {
    const auto& m = model->meshes[i];
    auto data = std::make_shared<Storage>();
    for (auto v : m.vertices) {
      data->positions.push_back(v.position);
      data->normals.push_back(v.normal);
      data->tangents.push_back(v.tangent);
    }
    data->indices = m.indices;
    for (auto index : m.indices) data->uv.push_back(m.vertices.at(index).texCoord);
    auto geometry = std::make_shared<RenderGeometry>();
    geometry->owner = data;
    geometry->points = data->positions;
    geometry->normals = data->normals;
    geometry->tangents = data->tangents;
    geometry->indices = data->indices;
    geometry->cornerUvs["st"] = data->uv;
    RenderMesh mesh;
    mesh.geometry = geometry;
    mesh.material = std::to_string(m.material);
    mesh.revision = 1;
    mesh.primId = i + 1;
    scene.meshes[std::to_string(i)] = mesh;
  }
  return scene;
}
ImageProvider MakeImageProvider(const std::shared_ptr<Model>& model) {
  ImageProvider provider;
  provider.concurrency = 8;
  provider.estimate = [model](const TextureBinding& t) {
    const auto& image = model->textures.at(std::stoul(t.file));
    return size_t(image->width) * image->height * 12;
  };
  provider.decode = [model](const TextureBinding& t, int) {
    const auto& source = model->textures.at(std::stoul(t.file));
    DecodedImage image;
    image.width = source->width;
    image.height = source->height;
    image.bytes.resize(size_t(image.width) * image.height * 4);
    std::memcpy(image.bytes.data(), source->data, image.bytes.size());
    return image;
  };
  return provider;
}

}  // namespace whzengine
