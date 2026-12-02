#include "RenderScene.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace whzengine {
std::shared_ptr<const RenderGeometry> MakeRenderGeometry(std::vector<Vertex> vertices,
                                                         std::vector<uint32_t> indices) {
  if (std::ranges::any_of(indices, [&](uint32_t index) { return index >= vertices.size(); }))
    throw std::out_of_range("Mesh index is outside the vertex array");
  struct Storage {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
  };
  auto storage = std::make_shared<const Storage>(std::move(vertices), std::move(indices));
  auto geometry = std::make_shared<RenderGeometry>();
  geometry->vertices = storage->vertices;
  geometry->indices = storage->indices;
  geometry->owner = std::move(storage);
  return geometry;
}
}  // namespace whzengine
