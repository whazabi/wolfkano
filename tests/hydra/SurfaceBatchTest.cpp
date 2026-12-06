#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <numeric>
#include <random>
#include <stdexcept>

#include "engine/RenderScene.h"
#include "engine/SurfaceBatch.h"
#include "engine/SurfaceGeometry.h"

using namespace whzengine;
using namespace whzengine::detail;

namespace {
void Check(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}
bool Near(const glm::vec4& a, const glm::vec4& b, float tolerance = 1e-4f) {
  return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec4(tolerance)));
}
glm::vec4 Normal(const Geometry& g, size_t v) {
  return glm::vec4(UnpackNormal(g.attributes.at(v).normal), 0);
}
glm::vec4 Tangent(const Geometry& g, size_t v) {
  return UnpackTangent(g.attributes.at(v).tangent);
}
// The header at materialIndex * 16 and the default parameter block it points to.
std::pair<MaterialHeader, DefaultMaterialParams> ReadRecord(
    const std::vector<std::byte>& records, int32_t materialIndex) {
  MaterialHeader header;
  DefaultMaterialParams params;
  Check(materialIndex >= 0 &&
            size_t(materialIndex) * 16 + sizeof(header) <= records.size(),
        "material index outside the records");
  std::memcpy(&header, records.data() + materialIndex * 16, sizeof(header));
  Check(header.paramOffset % kMaterialRecordAlignment == 0 &&
            header.paramOffset + sizeof(params) <= records.size(),
        "parameter block outside the records");
  std::memcpy(&params, records.data() + header.paramOffset, sizeof(params));
  return {header, params};
}

void CheckPacking() {
  std::mt19937 random(7);
  std::normal_distribution<float> gaussian;
  for (int i = 0; i < 10000; ++i) {
    const glm::vec3 v = glm::normalize(glm::vec3(gaussian(random), gaussian(random),
                                                 gaussian(random)));
    Check(glm::length(UnpackNormal(PackNormal(v)) - v) < 1e-4f, "normal precision");
    const glm::vec4 t(v, i % 2 ? 1.f : -1.f);
    Check(Near(UnpackTangent(PackTangent(t)), t, 4e-4f), "tangent precision");
  }
  for (const glm::vec3 axis : {glm::vec3(1, 0, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, 1),
                               glm::vec3(0, 0, -1)}) {
    Check(UnpackNormal(PackNormal(axis)) == axis, "axis normals must be exact");
    Check(UnpackTangent(PackTangent(glm::vec4(axis, -1))) == glm::vec4(axis, -1),
          "axis tangents must be exact");
  }
  Check(UnpackNormal(PackNormal(glm::vec3(0))) == glm::vec3(0, 0, 1),
        "a zero normal decodes to +Z");
}

void CheckGeometry() {
  const std::array<glm::vec3, 3> points{{{0, 0, 2}, {2, 0, 2}, {0, 2, 2}}};
  const std::array<uint32_t, 3> triangle{0, 1, 2};
  const std::array<glm::vec2, 3> uv{{{0, 0}, {1, 0}, {0, 1}}};
  const std::array<glm::vec2, 3> secondary{{{1, 1}, {0, 1}, {1, 0}}};
  const std::array<glm::vec4, 1> authored{{{0, 1, 0, -1}}};
  auto source = std::make_shared<RenderGeometry>();
  source->indices = triangle;
  source->points = points;
  source->cornerTangents = authored;
  source->cornerUvs = {{"st", uv}, {"other", secondary}};
  auto geometry = BuildGeometry(source, {"st", "other"}, triangle);
  Check(geometry->center == glm::vec3(1, 1, 2) && geometry->extents == glm::vec3(1, 1, 0),
        "incorrect local bounds");
  Check(geometry->VertexCount() == 3 && geometry->indices == std::vector<uint32_t>{0, 1, 2} &&
            geometry->parts == std::vector<GeometryPart>{{0, 3, 0, 3}} &&
            geometry->vertexPoints == std::vector<uint32_t>{0, 1, 2},
        "incorrect triangle");
  for (size_t i = 0; i < triangle.size(); ++i) {
    Check(geometry->positions[i] == points[i], "incorrect position");
    Check(Tangent(*geometry, i) == (i ? glm::vec4(1, 0, 0, 1) : authored[0]),
          "incorrect tangent basis");
    Check(geometry->attributes[i].texCoord == uv[i], "incorrect UV selection");
  }
}

// A quad from two triangles sharing an edge, with per-point normals.
std::shared_ptr<RenderGeometry> Quad(std::vector<glm::vec2>& uvs) {
  static const std::array<glm::vec3, 4> points{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}};
  static const std::array<glm::vec3, 4> normals{
      {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}}};
  static const std::array<uint32_t, 6> indices{0, 1, 2, 2, 1, 3};
  auto source = std::make_shared<RenderGeometry>();
  source->points = points;
  source->normals = normals;
  source->indices = indices;
  if (!uvs.empty()) source->cornerUvs = {{"st", uvs}};
  return source;
}

void CheckWelding() {
  const std::array<uint32_t, 6> all{0, 1, 2, 3, 4, 5};
  // Shared corners with equal attributes weld; generated tangents average.
  std::vector<glm::vec2> uvs{{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}};
  auto geometry = BuildGeometry(Quad(uvs), {"st", ""}, all);
  Check(geometry->VertexCount() == 4 &&
            geometry->indices == std::vector<uint32_t>{0, 1, 2, 2, 1, 3} &&
            geometry->vertexPoints == std::vector<uint32_t>{0, 1, 2, 3},
        "shared corners did not weld");
  for (size_t v = 0; v < 4; ++v) {
    Check(Tangent(*geometry, v) == glm::vec4(1, 0, 0, 1), "incorrect averaged tangent");
    Check(Normal(*geometry, v) == glm::vec4(0, 0, 1, 0), "incorrect normal");
  }
  // A UV seam keeps separate vertices for the shared points.
  uvs = {{0, 0}, {1, 0}, {0, 1}, {5, 1}, {6, 0}, {6, 1}};
  geometry = BuildGeometry(Quad(uvs), {"st", ""}, all);
  Check(geometry->VertexCount() == 6 && geometry->vertexPoints ==
                                            std::vector<uint32_t>{0, 1, 2, 2, 1, 3},
        "UV seam welded");
  // The second triangle's UVs are mirrored. Its corners have the opposite
  // handedness, so the shared points keep separate vertices.
  uvs = {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, -1}};
  geometry = BuildGeometry(Quad(uvs), {"st", ""}, all);
  Check(geometry->VertexCount() == 6 && Tangent(*geometry, 0).w == 1 &&
            Tangent(*geometry, 5).w == -1,
        "handedness seam welded");
  // Subsets use the selected corners only.
  const std::array<uint32_t, 3> second{3, 4, 5};
  uvs.clear();
  geometry = BuildGeometry(Quad(uvs), {"st", ""}, second);
  Check(geometry->VertexCount() == 3 && geometry->vertexPoints ==
                                            std::vector<uint32_t>{2, 1, 3},
        "incorrect subset");
}

void CheckParts() {
  // A triangle fan with one shared center: every part repeats the center.
  constexpr size_t triangles = 10;
  std::vector<glm::vec3> points{{0, 0, 0}};
  std::vector<uint32_t> indices;
  for (size_t t = 0; t <= triangles; ++t)
    points.push_back({std::cos(float(t)), std::sin(float(t)), 0});
  for (size_t t = 0; t < triangles; ++t)
    indices.insert(indices.end(), {0, uint32_t(t + 1), uint32_t(t + 2)});
  auto source = std::make_shared<RenderGeometry>();
  source->points = points;
  source->indices = indices;
  std::vector<uint32_t> corners(indices.size());
  std::iota(corners.begin(), corners.end(), 0u);
  for (const GeometryLimits limits : {GeometryLimits{5, 1000}, GeometryLimits{1000, 9}}) {
    const auto geometry = BuildGeometry(source, {"st", ""}, corners, limits);
    Check(geometry->parts.size() > 1, "limits did not split the geometry");
    size_t index = 0;
    for (const auto& part : geometry->parts) {
      Check(part.firstIndex == index && part.vertexCount <= limits.vertices &&
                part.indexCount <= limits.indices && part.indexCount % 3 == 0,
            "incorrect part bounds");
      for (uint32_t i = part.firstIndex; i < part.firstIndex + part.indexCount; ++i) {
        const uint32_t v = geometry->indices[i];
        Check(v >= part.firstVertex && v < part.firstVertex + part.vertexCount,
              "part references another part's vertex");
        Check(geometry->positions[v] == points[indices[i]], "part changed a triangle");
      }
      index += part.indexCount;
    }
    Check(index == indices.size(), "parts lost triangles");
  }
}

void CheckImportedGeometry() {
  const glm::vec3 normal(0, 0, 1);
  const glm::vec4 tangent(0, 1, 0, -1);
  std::vector<Vertex> vertices = {
      {{0, 0, 2}, normal, tangent, {0, 0}, {0, 1}, -1, 0},
      {{2, 0, 2}, normal, tangent, {1, 0}, {0, 1}, -1, 0},
      {{0, 2, 2}, normal, tangent, {0, 1}, {0, 1}, -1, 0},
  };
  std::vector<uint32_t> indices = {1, 2, 0};
  const auto* vertexData = vertices.data();
  const auto* indexData = indices.data();
  const auto source = MakeRenderGeometry(std::move(vertices), std::move(indices));
  Check(source->vertices.data() == vertexData && source->indices.data() == indexData,
        "render geometry copied the imported arrays");
  bool rejected = false;
  try {
    MakeRenderGeometry({Vertex{}}, {1});
  } catch (const std::out_of_range&) {
    rejected = true;
  }
  Check(rejected, "render geometry accepted an invalid index");

  const std::array<uint32_t, 3> corners{0, 1, 2};
  const auto geometry = BuildGeometry(source, {"st", "unused"}, corners);
  const std::array<glm::vec2, 3> expectedUv{{{1, 0}, {0, 1}, {0, 0}}};
  Check(geometry->positions.front() == glm::vec3(2, 0, 2), "imported vertex order changed");
  for (size_t i = 0; i < corners.size(); ++i)
    Check(Normal(*geometry, i) == glm::vec4(normal, 0) && Tangent(*geometry, i) == tangent &&
              geometry->attributes[i].texCoord == expectedUv[i],
          "incorrect model vertex attributes");
}

void CheckBatching(size_t concurrency) {
  GeometryWorkers workers(concurrency);
  // Group 0: two parts of 40000 vertices; groups 1 and 2: one small part.
  constexpr uint32_t big = 40000, small = 3;
  std::vector<glm::vec3> positions(2 * big);
  std::vector<SurfaceAttributes> attributes(positions.size());
  std::vector<uint32_t> indices;
  for (uint32_t v = 0; v < positions.size(); ++v) {
    positions[v] = {float(v), 2, 3};
    attributes[v] = {v, ~v, {float(v), 1}};
  }
  // Each part indexes its own vertices in reverse order, twice.
  for (uint32_t part = 0; part < 2; ++part)
    for (int repeat = 0; repeat < 2; ++repeat)
      for (uint32_t v = 0; v < big - big % 3; ++v)
        indices.push_back(part * big + big - 1 - v);
  const uint32_t partIndices = 2 * (big - big % 3);
  const std::array<GeometryPart, 2> bigParts{
      {{0, partIndices, 0, big}, {partIndices, partIndices, big, big}}};
  const std::array<uint32_t, 3> smallIndices{2, 0, 1};
  const std::array<GeometryPart, 1> smallParts{{{0, 3, 0, small}}};

  std::array<BatchSource, 3> sources;
  sources[0].positions = positions;
  sources[0].attributes = attributes;
  sources[0].indices = indices;
  sources[0].parts = bigParts;
  sources[0].ids = {17, 3};
  const auto view1 = (VkImageView)(uintptr_t)1;
  const auto view2 = (VkImageView)(uintptr_t)2;
  // Wrap modes become sampler-table indices in the parameter block.
  const auto material0 = DefaultMaterialRecord({.25f, .5f, .75f}, .3f, .6f,
                                               {view1, view1, {}, {}}, {1, 2, 3, 4});
  // displayColor of a mesh without material.
  const auto material1 = DefaultMaterialRecord({.2f, .65f, .9f}, 0, .5f);
  const auto material2 = DefaultMaterialRecord(
      glm::vec3(1), 0, .5f, std::array<VkImageView, 4>{nullptr, nullptr, view2, nullptr});
  const std::array materials{&material0, &material1, &material2};
  sources[0].material = &material0;
  for (size_t s = 1; s < 3; ++s) {
    sources[s].positions = std::span(positions).subspan(5, small);
    sources[s].attributes = std::span(attributes).subspan(5, small);
    sources[s].indices = smallIndices;
    sources[s].parts = smallParts;
  }
  sources[1].ids = {22, -1};
  sources[1].material = &material1;
  sources[2].ids = {31, 8};
  sources[2].material = &material2;
  // Vertex limit: one big part per batch; the small part fits beside the second.
  const BatchLimits limits{big + small, 1 << 20, 4, 1};
  size_t batch = 0;
  PlanSurfaceBatches(sources, limits, [&](const SurfaceBatchPlan& plan) {
    using Expected = std::vector<std::pair<size_t, size_t>>;  // (group, part)
    const Expected expected = batch == 0   ? Expected{{0, 0}}
                              : batch == 1 ? Expected{{0, 1}, {1, 0}}
                                           : Expected{{2, 0}};
    Check(plan.ranges.size() == expected.size(), "incorrect vertex or texture split");
    // One default record (64-byte header, 32-byte parameters) per group.
    Check(plan.textures.size() == 1 && plan.materials.size() == expected.size() * 96,
          "incorrect material table");
    Check(plan.binKeys == std::vector<uint64_t>{0} &&
              plan.binFirst == std::vector<uint32_t>{0, uint32_t(expected.size())},
          "default materials must share one bin");
    const auto [h0, p0] = ReadRecord(plan.materials, 0);
    Check(p0.textures == (batch == 2 ? glm::ivec4(-1, -1, 0, -1) : glm::ivec4(0, 0, -1, -1)),
          "incorrect texture indices");
    if (batch == 0)
      Check(p0.samplers == glm::uvec4(1, 2, 3, 4), "sampler indices lost");
    const size_t alignment = 256;
    const auto data = FillSurfaceBatch(sources, plan, workers, alignment);
    Check(data.layout.attributesOffset % alignment == 0 &&
              data.layout.attributesOffset >= plan.vertexCount * kSurfacePositionBytes,
          "incorrect attribute stream offset");
    const auto* outPositions = reinterpret_cast<const glm::vec3*>(data.vertices.get());
    const auto* outAttributes = reinterpret_cast<const SurfaceAttributes*>(
        data.vertices.get() + data.layout.attributesOffset);
    size_t vertexBase = 0, indexBase = 0;
    for (size_t i = 0; i < expected.size(); ++i) {
      const auto [group, part] = expected[i];
      const auto& range = plan.ranges[i];
      const GeometryPart& source = sources[group].parts[part];
      const auto& draw = plan.commands.at(i);
      const int material = int(i) * 96 / 16;
      const auto [record, params] = ReadRecord(plan.materials, material);
      const auto& expect = materials[group]->header;
      Check(record.baseColor == expect.baseColor && record.emission == expect.emission &&
                record.roughness == expect.roughness &&
                record.paramOffset == uint32_t(material * 16 + 64),
            "material record lost the base color or factors");
      if (group == 1)
        Check(params.textures == glm::ivec4(-1), "a draw without material got textures");
      Check(range.group == group && range.part == part &&
                range.vertexDestination == vertexBase && range.indexDestination == indexBase,
            "incorrect range");
      Check(plan.groups.at(i) == group && draw.command.firstIndex == indexBase &&
                draw.command.indexCount == source.indexCount &&
                draw.command.instanceCount == 1 && draw.command.vertexOffset == 0 &&
                draw.command.firstInstance == 0 && draw.meshIndex == i &&
                draw.materialIndex == material && plan.ids.at(i) == sources[group].ids,
            "incorrect draw record or picking IDs");
      for (size_t v = 0; v < source.vertexCount; ++v) {
        const size_t from = source.firstVertex + v;
        const auto& a = outAttributes[vertexBase + v];
        const auto& b = sources[group].attributes[from];
        Check(outPositions[vertexBase + v] == sources[group].positions[from] &&
                  a.normal == b.normal && a.tangent == b.tangent && a.texCoord == b.texCoord,
              "incorrect object-space vertex");
      }
      for (size_t k = 0; k < source.indexCount; ++k)
        Check(data.indices[indexBase + k] ==
                  sources[group].indices[source.firstIndex + k] - source.firstVertex +
                      vertexBase,
              "incorrect rebased index");
      vertexBase += source.vertexCount;
      indexBase += source.indexCount;
    }
    Check(plan.vertexCount == vertexBase && plan.indexCount == indexBase,
          "incorrect batch totals");
    ++batch;
  });
  Check(batch == 3, "missing batch");
  size_t singleDraws = 0;
  PlanSurfaceBatches(sources, {2 * big + small, 1 << 20, 1, 4},
                     [&](const SurfaceBatchPlan& plan) {
                       Check(plan.commands.size() == 1, "incorrect draw limit");
                       ++singleDraws;
                     });
  Check(singleDraws == 4, "missing draw");
  size_t indexSplits = 0;
  PlanSurfaceBatches(sources, {1 << 20, partIndices, 8, 4},
                     [&](const SurfaceBatchPlan& plan) {
                       Check(plan.indexCount <= partIndices, "index limit exceeded");
                       ++indexSplits;
                     });
  Check(indexSplits == 3, "incorrect index limit split");
}

// Draws are sorted into one bin per shader key; a group's parts share one
// record; textures are patched at the offsets the material names.
void CheckBins() {
  std::vector<glm::vec3> positions(12, glm::vec3(0));
  std::vector<SurfaceAttributes> attributes(12);
  const std::array<uint32_t, 6> indices{0, 1, 2, 0, 1, 2};
  const std::array<GeometryPart, 2> twoParts{{{0, 3, 0, 3}, {3, 3, 0, 3}}};
  const std::array<GeometryPart, 1> onePart{{{0, 3, 0, 3}}};
  const auto view = (VkImageView)(uintptr_t)7;

  MaterialRecord custom;  // A generated shader's record: 48 bytes of parameters.
  custom.shaderKey = 0xabcdef0123ull;
  custom.header.baseColor = glm::vec4(.1f, .2f, .3f, 1);
  custom.params.resize(40);
  for (size_t b = 0; b < custom.params.size(); ++b) custom.params[b] = std::byte(b);
  custom.textures = {{view, 20}, {{}, 36}};
  const auto plain = DefaultMaterialRecord(glm::vec3(.5f), 0, .5f, {view, {}, {}, {}});

  std::array<BatchSource, 4> sources;
  for (size_t s = 0; s < sources.size(); ++s) {
    sources[s].positions = positions;
    sources[s].attributes = attributes;
    sources[s].indices = indices;
    sources[s].parts = s == 1 ? std::span<const GeometryPart>(twoParts) : onePart;
    sources[s].ids = {int(s), 0};
  }
  sources[0].material = &plain;
  sources[1].material = &custom;  // Two parts, one record.
  sources[2].material = nullptr;  // Default constants, default bin.
  sources[3].material = &custom;

  size_t batches = 0;
  PlanSurfaceBatches(sources, {1 << 10, 1 << 10, 16, 4}, [&](const SurfaceBatchPlan& plan) {
    ++batches;
    Check(plan.binKeys == std::vector<uint64_t>{0, custom.shaderKey} &&
              plan.binFirst == std::vector<uint32_t>{0, 2, 5},
          "incorrect bins");
    // meshIndex order is plan order: 0, 1a, 1b, 2, 3.
    const std::vector<uint32_t> meshes{0, 3, 1, 2, 4};
    for (size_t i = 0; i < plan.commands.size(); ++i) {
      const auto& c = plan.commands[i];
      Check(c.meshIndex == meshes[i] && c.bin == (i < 2 ? 0u : 1u),
            "commands not sorted by bin with their mesh indices");
      Check(plan.ids.at(c.meshIndex) == sources[plan.groups.at(c.meshIndex)].ids,
            "picking IDs do not follow meshIndex");
    }
    // Records: plain (96 B), custom (64 + 48 B), default (96 B); group 3 reuses
    // nothing across groups, so it gets its own custom record.
    Check(plan.materials.size() == 96 + 112 + 96 + 112, "incorrect record sizes");
    const auto& c1a = plan.commands[2];
    const auto& c1b = plan.commands[3];
    Check(c1a.materialIndex == c1b.materialIndex && c1a.materialIndex == 96 / 16,
          "a group's parts do not share one record");
    MaterialHeader header;
    std::memcpy(&header, plan.materials.data() + c1a.materialIndex * 16, sizeof(header));
    Check(header.baseColor == custom.header.baseColor &&
              header.shaderKey == uint32_t(custom.shaderKey) &&
              header.paramOffset == 96 + 64,
          "incorrect custom header");
    const std::byte* block = plan.materials.data() + header.paramOffset;
    int32_t texture = 0, missing = 0;
    std::memcpy(&texture, block + 20, 4);
    std::memcpy(&missing, block + 36, 4);
    Check(texture == 0 && missing == -1, "texture indices not patched");
    Check(block[0] == std::byte(0) && block[19] == std::byte(19) && block[35] == std::byte(35) &&
              block[40] == std::byte(0) && block[47] == std::byte(0),
          "parameters not copied or padded");
    // Both materials use the same view: one batch texture.
    Check(plan.textures.size() == 1, "shared view not deduplicated");
  });
  Check(batches == 1, "bins split the batch");

  // A material byte limit flushes before a record would not fit.
  size_t limited = 0;
  BatchLimits limits{1 << 10, 1 << 10, 16, 4};
  limits.materialBytes = 96 + 112;
  PlanSurfaceBatches(sources, limits, [&](const SurfaceBatchPlan& plan) {
    Check(plan.materials.size() <= limits.materialBytes, "material byte limit exceeded");
    ++limited;
  });
  Check(limited == 2, "incorrect material byte split");
}
}  // namespace

int main() {
  CheckPacking();
  CheckGeometry();
  CheckWelding();
  CheckParts();
  CheckImportedGeometry();
  for (size_t workers : {1, 4, 8}) CheckBatching(workers);
  CheckBins();
}
