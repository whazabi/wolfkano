#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <span>
#include <vector>

#include "GeometryWorkers.h"
#include "MeshData.h"
#include "SurfaceGeometry.h"
#include "SurfaceVertex.h"

namespace whzengine::detail {
// A texture of a material: its image and where the planner writes the image's
// batch-local index (int32, -1 when view is null) into the parameter block.
struct MaterialTexture {
  VkImageView view = VK_NULL_HANDLE;
  uint32_t offset = 0;
};
// A material as batches store it: the header, the parameter block of its
// shader (a multiple of 16 bytes) and the textures it references. Draws with
// the same shaderKey share a bin, and so a pipeline.
struct MaterialRecord {
  MaterialHeader header;
  uint64_t shaderKey = 0;  // 0: the default G-buffer shader
  std::vector<std::byte> params;
  std::vector<MaterialTexture> textures;
};
// The default shader's record: constants plus four optional textures
// (DefaultMaterialParams order) with their sampler-table indices.
inline MaterialRecord DefaultMaterialRecord(glm::vec3 baseColor, float metallic,
                                            float roughness,
                                            const std::array<VkImageView, 4>& views = {},
                                            const std::array<uint32_t, 4>& samplers = {}) {
  MaterialRecord record;
  record.header.baseColor = glm::vec4(baseColor, 1);
  record.header.emission.a = metallic;
  record.header.roughness = roughness;
  DefaultMaterialParams params;
  for (int i = 0; i < DefaultMaterialParams::SlotCount; ++i) {
    params.samplers[i] = samplers[i];
    if (views[i])
      record.textures.push_back(
          {views[i], uint32_t(offsetof(DefaultMaterialParams, textures) + i * 4)});
  }
  record.params.resize(sizeof(params));
  std::memcpy(record.params.data(), &params, sizeof(params));
  return record;
}
struct BatchSource {
  // Object-space vertices and their triangles; draw transforms are applied by
  // the vertex shaders. Each part becomes one draw.
  std::span<const glm::vec3> positions;
  std::span<const SurfaceAttributes> attributes;
  std::span<const uint32_t> indices;
  std::span<const GeometryPart> parts;
  glm::ivec2 ids{};
  // Null draws with DefaultMaterialRecord's constants (white, dielectric).
  const MaterialRecord* material = nullptr;
};
struct BatchLimits {
  size_t vertices = 0, indices = 0, draws = 0, textures = 0;
  size_t materialBytes = SIZE_MAX;
};
inline size_t MaterialRecordBytes(const MaterialRecord& m) {
  return sizeof(MaterialHeader) + (m.params.size() + kMaterialRecordAlignment - 1) /
                                      kMaterialRecordAlignment * kMaterialRecordAlignment;
}
struct SurfaceBatchPlan {
  // One part of one group: where its vertices and indices live in the batch.
  struct Range {
    size_t group, part;
    size_t vertexSource, vertexDestination, vertexCount;
    size_t indexSource, indexDestination, indexCount;
  };
  std::vector<Range> ranges;
  // First group and material texture using each view.
  std::vector<std::pair<size_t, size_t>> textures;
  // Sorted by bin; bin b holds commands [binFirst[b], binFirst[b + 1]).
  std::vector<SurfaceDrawCommand> commands;
  std::vector<uint64_t> binKeys;
  std::vector<uint32_t> binFirst;
  // Per bin: some record in it has kMaterialFlagShadowMasked.
  std::vector<uint8_t> binMasked;
  // Per bin: its records have kMaterialFlagTransmissive. Transmissive and
  // other records never share a bin, even with one shader.
  std::vector<uint8_t> binTransmissive;
  // Material records, each kMaterialRecordAlignment aligned; one per group.
  std::vector<std::byte> materials;
  // Indexed by meshIndex.
  std::vector<glm::ivec2> ids;
  std::vector<size_t> groups;
  size_t vertexCount = 0, indexCount = 0;
};
// Appends a record and returns its materialIndex (byte offset / 16).
inline int32_t AppendMaterialRecord(std::vector<std::byte>& out, const MaterialRecord& m,
                                    std::span<const int32_t> textureIndices) {
  const size_t offset = out.size();
  out.resize(offset + MaterialRecordBytes(m));
  MaterialHeader header = m.header;
  header.shaderKey = uint32_t(m.shaderKey);
  header.paramOffset = uint32_t(offset + sizeof(MaterialHeader));
  std::memcpy(out.data() + offset, &header, sizeof(header));
  std::byte* block = out.data() + header.paramOffset;
  std::memcpy(block, m.params.data(), m.params.size());
  for (size_t t = 0; t < m.textures.size(); ++t)
    std::memcpy(block + m.textures[t].offset, &textureIndices[t], sizeof(int32_t));
  return int32_t(offset / kMaterialRecordAlignment);
}

// Every part must fit limits.vertices and limits.indices (BuildGeometry's limits).
template <class Consume>
void PlanSurfaceBatches(std::span<const BatchSource> sources, const BatchLimits& limits,
                        Consume&& consume) {
  static const MaterialRecord kDefault = DefaultMaterialRecord(glm::vec3(1), 0, .5f);
  SurfaceBatchPlan plan;
  std::map<VkImageView, int32_t> textures;
  // Record of each group already in the batch, and each bin's key.
  std::map<size_t, int32_t> records;
  std::map<std::pair<uint64_t, bool>, uint32_t> bins;
  auto flush = [&] {
    if (plan.commands.empty()) return;
    // Bins in first-use order; the sort keeps each bin's draws in plan order.
    std::stable_sort(plan.commands.begin(), plan.commands.end(),
                     [](const auto& a, const auto& b) { return a.bin < b.bin; });
    plan.binFirst.assign(plan.binKeys.size() + 1, 0);
    for (const auto& c : plan.commands) ++plan.binFirst[c.bin + 1];
    for (size_t b = 1; b < plan.binFirst.size(); ++b)
      plan.binFirst[b] += plan.binFirst[b - 1];
    consume(plan);
    plan = {};
    textures.clear();
    records.clear();
    bins.clear();
  };
  std::vector<int32_t> maps;
  for (size_t group = 0; group < sources.size(); ++group) {
    const auto& s = sources[group];
    const MaterialRecord& material = s.material ? *s.material : kDefault;
    for (size_t p = 0; p < s.parts.size(); ++p) {
      const GeometryPart& part = s.parts[p];
      size_t newViews = 0, recordBytes = 0;
      if (!records.contains(group)) {
        recordBytes = MaterialRecordBytes(material);
        for (size_t t = 0; t < material.textures.size(); ++t) {
          const VkImageView view = material.textures[t].view;
          bool repeated = false;
          for (size_t u = 0; u < t; ++u) repeated |= material.textures[u].view == view;
          newViews += view && !repeated && !textures.contains(view);
        }
      }
      if (plan.commands.size() == limits.draws ||
          plan.materials.size() + recordBytes > limits.materialBytes ||
          plan.vertexCount + part.vertexCount > limits.vertices ||
          plan.indexCount + part.indexCount > limits.indices ||
          textures.size() + newViews > limits.textures)
        flush();

      // Every draw has a record: without one the G-buffer shader would fall
      // back to placeholder values. A group's parts share one record.
      auto record = records.find(group);
      if (record == records.end()) {
        maps.assign(material.textures.size(), -1);
        for (size_t t = 0; t < maps.size(); ++t) {
          const VkImageView view = material.textures[t].view;
          if (!view) continue;
          auto [it, inserted] = textures.try_emplace(view, plan.textures.size());
          if (inserted) plan.textures.emplace_back(group, t);
          maps[t] = it->second;
        }
        record = records.emplace(group, AppendMaterialRecord(plan.materials, material, maps))
                     .first;
      }
      const bool transmissive = material.header.flags & kMaterialFlagTransmissive;
      auto [bin, newBin] =
          bins.try_emplace({material.shaderKey, transmissive}, uint32_t(bins.size()));
      if (newBin) {
        plan.binKeys.push_back(material.shaderKey);
        plan.binMasked.push_back(0);
        plan.binTransmissive.push_back(transmissive);
      }
      if (material.header.flags & kMaterialFlagShadowMasked) plan.binMasked[bin->second] = 1;
      // Indices are batch-absolute, so every draw has a zero vertex offset.
      VkDrawIndexedIndirectCommand cmd{part.indexCount, 1,
                                       static_cast<uint32_t>(plan.indexCount), 0, 0};
      plan.commands.push_back(
          {cmd, static_cast<uint32_t>(plan.ids.size()), record->second, bin->second});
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
