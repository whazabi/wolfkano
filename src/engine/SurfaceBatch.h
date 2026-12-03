#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <span>

#include "GeometryWorkers.h"
#include "MeshData.h"
#include "SurfaceGeometry.h"
#include "SurfaceVertex.h"

namespace whzengine::detail {
struct BatchSource {
  // Object-space vertices and their triangles; draw transforms are applied by
  // the vertex shaders. Each part becomes one draw.
  std::span<const glm::vec3> positions;
  std::span<const SurfaceAttributes> attributes;
  std::span<const uint32_t> indices;
  std::span<const GeometryPart> parts;
  glm::ivec2 ids{};
  // Constant base color, multiplied with the base color texture if any:
  // the material's diffuse color, or displayColor without a usable material.
  glm::vec3 baseColor{1};
  float metallic = 0, roughness = .5f;
  std::array<VkImageView, 4> views{};
};
struct BatchLimits {
  size_t vertices = 0, indices = 0, draws = 0, textures = 0;
};
struct SurfaceBatchPlan {
  // One part of one group: where its vertices and indices live in the batch.
  struct Range {
    size_t group, part;
    size_t vertexSource, vertexDestination, vertexCount;
    size_t indexSource, indexDestination, indexCount;
  };
  std::vector<Range> ranges;
  std::vector<std::pair<size_t, size_t>>
      textures;  // First group and slot using each view.
  std::vector<IndirectDrawAndMeshData> commands;
  std::vector<Material> materials;
  std::vector<glm::ivec2> ids;
  std::vector<size_t> groups;
  size_t vertexCount = 0, indexCount = 0;
};

// Every part must fit limits.vertices and limits.indices (BuildGeometry's limits).
template <class Consume>
void PlanSurfaceBatches(std::span<const BatchSource> sources, const BatchLimits& limits,
                        Consume&& consume) {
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
    for (size_t p = 0; p < s.parts.size(); ++p) {
      const GeometryPart& part = s.parts[p];
      size_t newViews = 0;
      for (auto it = s.views.begin(); it != s.views.end(); ++it)
        if (*it && !textures.contains(*it) && std::find(s.views.begin(), it, *it) == it)
          ++newViews;
      if (plan.commands.size() == limits.draws ||
          plan.vertexCount + part.vertexCount > limits.vertices ||
          plan.indexCount + part.indexCount > limits.indices ||
          textures.size() + newViews > limits.textures)
        flush();

      std::array<int32_t, 4> maps{-1, -1, -1, -1};
      for (size_t i = 0; i < maps.size(); ++i) {
        if (!s.views[i]) continue;
        auto [it, inserted] = textures.try_emplace(s.views[i], plan.textures.size());
        if (inserted) plan.textures.emplace_back(group, i);
        maps[i] = it->second;
      }
      // Every draw has a record: without one the G-buffer shader would fall
      // back to placeholder values.
      const auto material = static_cast<int32_t>(plan.materials.size());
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
                                .baseColor = glm::vec4(s.baseColor, 1)});
      // Indices are batch-absolute, so every draw has a zero vertex offset.
      VkDrawIndexedIndirectCommand cmd{part.indexCount, 1,
                                       static_cast<uint32_t>(plan.indexCount), 0, 0};
      plan.commands.push_back({cmd, static_cast<uint32_t>(plan.ids.size()), material});
      plan.ids.push_back(s.ids);
      plan.groups.push_back(group);
      plan.ranges.push_back({group, p, part.firstVertex, plan.vertexCount, part.vertexCount,
                             part.firstIndex, plan.indexCount, part.indexCount});
      plan.vertexCount += part.vertexCount;
      plan.indexCount += part.indexCount;
    }
  }
  flush();
}

// Byte layout of a batch vertex buffer: positions, then attributes at an
// offset that satisfies the storage buffer descriptor alignment.
struct SurfaceBatchLayout {
  size_t vertexCount = 0, attributesOffset = 0, bytes = 0;
  SurfaceBatchLayout(size_t vertices, size_t alignment) : vertexCount(vertices) {
    alignment = std::max<size_t>(alignment, 16);
    attributesOffset =
        (vertices * kSurfacePositionBytes + alignment - 1) / alignment * alignment;
    bytes = std::max<size_t>(attributesOffset + vertices * sizeof(SurfaceAttributes), 16);
  }
  size_t PositionsBytes() const { return vertexCount * kSurfacePositionBytes; }
  size_t AttributesBytes() const { return vertexCount * sizeof(SurfaceAttributes); }
};

struct SurfaceBatchData {
  SurfaceBatchLayout layout{0, 16};
  // Allocated without initializing gigabytes on the render thread; the fill
  // writes every vertex and index.
  std::unique_ptr<std::byte[]> vertices;
  std::unique_ptr<uint32_t[]> indices;
};
// Copies one range's vertices into a batch vertex buffer laid out by `layout`,
// starting `offset` vertices into the range.
inline void CopyBatchVertices(const BatchSource& s, const SurfaceBatchPlan::Range& range,
                              size_t offset, size_t count, std::byte* positions,
                              std::byte* attributes) {
  std::memcpy(positions + (range.vertexDestination + offset) * kSurfacePositionBytes,
              s.positions.data() + range.vertexSource + offset,
              count * kSurfacePositionBytes);
  std::memcpy(attributes + (range.vertexDestination + offset) * sizeof(SurfaceAttributes),
              s.attributes.data() + range.vertexSource + offset,
              count * sizeof(SurfaceAttributes));
}
inline SurfaceBatchData FillSurfaceBatch(std::span<const BatchSource> sources,
                                         const SurfaceBatchPlan& plan,
                                         GeometryWorkers& workers, size_t alignment) {
  SurfaceBatchData data{SurfaceBatchLayout(plan.vertexCount, alignment)};
  data.vertices = std::make_unique_for_overwrite<std::byte[]>(data.layout.bytes);
  data.indices = std::make_unique_for_overwrite<uint32_t[]>(std::max<size_t>(plan.indexCount, 1));
  // The alignment gap and an empty buffer's minimum size are never read.
  std::memset(data.vertices.get() + data.layout.PositionsBytes(), 0,
              data.layout.attributesOffset - data.layout.PositionsBytes());
  std::byte* positions = data.vertices.get();
  std::byte* attributes = positions + data.layout.attributesOffset;
  // Jobs of bounded size so large parts use several workers.
  constexpr size_t vertexChunk = 1 << 14, indexChunk = 3 << 14;
  struct Job {
    size_t range, offset, count;
    bool indices;
  };
  std::vector<Job> jobs;
  for (size_t r = 0; r < plan.ranges.size(); ++r) {
    const auto& range = plan.ranges[r];
    for (size_t o = 0; o < range.vertexCount; o += vertexChunk)
      jobs.push_back({r, o, std::min(vertexChunk, range.vertexCount - o), false});
    for (size_t o = 0; o < range.indexCount; o += indexChunk)
      jobs.push_back({r, o, std::min(indexChunk, range.indexCount - o), true});
  }
  workers.Run(jobs.size(), plan.vertexCount + plan.indexCount, [&](size_t j) {
    const Job& job = jobs[j];
    const auto& range = plan.ranges[job.range];
    const BatchSource& s = sources[range.group];
    if (!job.indices) {
      CopyBatchVertices(s, range, job.offset, job.count, positions, attributes);
      return;
    }
    // Part indices are geometry-relative; rebase them onto the batch.
    const uint32_t* source = s.indices.data() + range.indexSource + job.offset;
    uint32_t* destination = data.indices.get() + range.indexDestination + job.offset;
    const auto rebase = uint32_t(range.vertexDestination - range.vertexSource);
    for (size_t k = 0; k < job.count; ++k) destination[k] = source[k] + rebase;
  });
  return data;
}
}  // namespace whzengine::detail
