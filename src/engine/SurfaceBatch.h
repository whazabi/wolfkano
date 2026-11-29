#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <span>

#include "GeometryWorkers.h"
#include "MeshData.h"

namespace whzengine::detail {
struct BatchSource {
  std::span<const Vertex> corners;
  glm::mat4 transform{1};
  glm::mat3 linear{1}, normalMatrix{1};
  float handedness = 1;
  glm::ivec2 ids{};
  bool supported = false;
  float metallic = 0, roughness = 0;
  std::array<VkImageView, 4> views{};
};
struct SurfaceBatchPlan {
  struct Range {
    size_t group, source, destination, count;
    int32_t material;
  };
  std::vector<Range> ranges;
  std::vector<std::pair<size_t, size_t>>
      textures;  // First group and slot using each view.
  std::vector<IndirectDrawAndMeshData> commands;
  std::vector<Material> materials;
  std::vector<glm::ivec2> ids;
  std::vector<size_t> groups;
  size_t count = 0;
};

template <class Consume>
void PlanSurfaceBatches(std::span<const BatchSource> sources, size_t maxVertices,
                        size_t maxDraws, size_t textureCapacity, Consume&& consume) {
  SurfaceBatchPlan plan;
  std::map<VkImageView, int32_t> textures;
  auto flush = [&] {
    if (plan.commands.empty()) return;
    if (plan.materials.empty())
      plan.materials.push_back({.padding = glm::vec2(0), .baseColor = glm::vec4(1)});
    consume(plan);
    plan = {};
    textures.clear();
  };
  for (size_t group = 0; group < sources.size(); ++group) {
    const auto& s = sources[group];
    for (size_t start = 0; start < s.corners.size();) {
      size_t newViews = 0;
      for (auto it = s.views.begin(); it != s.views.end(); ++it)
        if (*it && !textures.contains(*it) && std::find(s.views.begin(), it, *it) == it)
          ++newViews;
      if (plan.commands.size() == maxDraws || maxVertices - plan.count < 3 ||
          textures.size() + newViews > textureCapacity)
        flush();

      std::array<int32_t, 4> maps{-1, -1, -1, -1};
      for (size_t i = 0; i < maps.size(); ++i) {
        if (!s.views[i]) continue;
        auto [it, inserted] = textures.try_emplace(s.views[i], plan.textures.size());
        if (inserted) plan.textures.emplace_back(group, i);
        maps[i] = it->second;
      }
      int32_t material = -1;
      if (s.supported) {
        material = static_cast<int32_t>(plan.materials.size());
        plan.materials.push_back({.baseColorTextureId = maps[0],
                                  .baseColorSamplerId = 0,
                                  .metallicRoughnessTextureId = maps[1],
                                  .metallicRoughnessSamplerId = 0,
                                  .normalTextureId = maps[2],
                                  .normalSamplerId = 0,
                                  .emissiveTextureId = maps[3],
                                  .emissiveSamplerId = 0,
                                  .metallicFactor = s.metallic,
                                  .roughnessFactor = s.roughness,
                                  .padding = glm::vec2(0),
                                  .baseColor = glm::vec4(1)});
      }
      const size_t count =
          std::min(s.corners.size() - start, (maxVertices - plan.count) / 3 * 3);
      VkDrawIndexedIndirectCommand cmd{static_cast<uint32_t>(count), 1,
                                       static_cast<uint32_t>(plan.count), 0, 0};
      plan.commands.push_back({cmd, static_cast<uint32_t>(plan.ids.size()), material});
      plan.ids.push_back(s.ids);
      plan.groups.push_back(group);
      constexpr size_t chunk = 3 * 4096;
      for (size_t offset = 0; offset < count; offset += chunk)
        plan.ranges.push_back({group, start + offset, plan.count + offset,
                               std::min(chunk, count - offset), material});
      plan.count += count;
      start += count;
    }
  }
  flush();
}

struct SurfaceBatchData {
  // Allocate the GPU's byte representation without initializing gigabytes on
  // the render thread. Every slot receives one fully initialized Vertex.
  using PackedVertex = std::array<std::byte, sizeof(Vertex)>;
  std::unique_ptr<PackedVertex[]> vertices;
  std::unique_ptr<uint32_t[]> indices;
};
inline SurfaceBatchData FillSurfaceBatch(std::span<const BatchSource> sources,
                                         const SurfaceBatchPlan& plan,
                                         GeometryWorkers& workers) {
  SurfaceBatchData data{
      std::make_unique_for_overwrite<SurfaceBatchData::PackedVertex[]>(plan.count),
      std::make_unique_for_overwrite<uint32_t[]>(plan.count)};
  workers.Run(plan.ranges.size(), plan.count, [&](size_t i) {
    const auto& range = plan.ranges[i];
    const auto& s = sources[range.group];
    for (size_t j = 0; j < range.count; ++j) {
      const auto& v = s.corners[range.source + j];
      const size_t dest = range.destination + j;
      data.indices[dest] = static_cast<uint32_t>(dest);
      const Vertex vertex{
          glm::vec3(s.transform * glm::vec4(v.position, 1)),
          s.normalMatrix * v.normal,
          glm::vec4(s.linear * glm::vec3(v.tangent), v.tangent.w * s.handedness),
          v.texCoord,
          v.texCoord1,
          range.material,
          0};
      data.vertices[dest] = std::bit_cast<SurfaceBatchData::PackedVertex>(vertex);
    }
  });
  return data;
}
}  // namespace whzengine::detail
