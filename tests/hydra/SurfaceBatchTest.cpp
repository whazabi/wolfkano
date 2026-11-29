#include <glm/gtc/matrix_transform.hpp>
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
  for (size_t i = 0; i < triangle.size(); ++i) {
    const auto& v = geometry->corners.at(i);
    Check(v.tangent == (i ? glm::vec4(1, 0, 0, 1) : authored[0]),
          "incorrect tangent basis");
    Check(v.texCoord == uv[i] && v.texCoord1 == secondary[i], "incorrect UV selection");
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
  Check(geometry->corners.front().position == glm::vec3(2, 0, 2),
        "imported vertex order changed");
  for (size_t i = 0; i < corners.size(); ++i) {
    const auto& vertex = geometry->corners.at(i);
    Check(vertex.normal == normal && vertex.tangent == tangent &&
              vertex.texCoord == expectedUv[i] && vertex.texCoord1 == glm::vec2(0),
          "incorrect model vertex attributes");
  }
  const auto sharedUv = BuildGeometry(source, {"st", "st"}, corners);
  Check(sharedUv->corners.front().texCoord1 == expectedUv.front(),
        "model UVs should supply both slots when they request the same set");
}

void CheckBatching(size_t concurrency) {
  GeometryWorkers workers(concurrency);
  std::vector<Vertex> corners(3 * 32769);
  for (size_t i = 0; i < corners.size(); ++i) {
    auto& v = corners[i];
    v.position = {float(i), 2, 3};
    v.normal = {2, 4, 1};
    v.tangent = {1, 1, 0, -1};
    v.texCoord = {0, 1};
    v.texCoord1 = {1, 0};
  }
  std::array<BatchSource, 3> sources;
  for (auto& s : sources) {
    s.corners = corners;
    s.transform = glm::scale(glm::mat4(1), glm::vec3(-2, 4, 1));
    s.linear = glm::mat3(s.transform);
    s.normalMatrix = glm::inverseTranspose(s.linear);
    s.handedness = -1;
    s.ids = {17, 3};
  }
  // One draw spans multiple jobs. Splitting it at the vertex limit resets firstIndex.
  sources[0].supported = true;
  sources[1].corners = sources[2].corners = std::span(corners).first(3);
  sources[1].ids = {22, -1};
  sources[2].supported = true;
  sources[2].ids = {31, 8};
  const auto view1 = (VkImageView)(uintptr_t)1;
  const auto view2 = (VkImageView)(uintptr_t)2;
  sources[0].views = {view1, view1, {}, {}};
  sources[2].views[2] = view2;
  const size_t maxVertices = corners.size() - 3;
  size_t batch = 0;
  PlanSurfaceBatches(sources, maxVertices, 4, 1, [&](const SurfaceBatchPlan& plan) {
    const std::vector<size_t> expected = batch == 0   ? std::vector<size_t>{0}
                                         : batch == 1 ? std::vector<size_t>{0, 1}
                                                      : std::vector<size_t>{2};
    Check(plan.groups == expected, "incorrect vertex or texture split");
    Check(plan.textures.size() == 1 && plan.materials.size() == 1,
          "incorrect material table");
    const auto& m = plan.materials[0];
    Check(m.baseColorTextureId == (batch == 2 ? -1 : 0) &&
              m.metallicRoughnessTextureId == m.baseColorTextureId &&
              m.normalTextureId == (batch == 2 ? 0 : -1) && m.emissiveTextureId == -1,
          "incorrect texture indices");
    const auto data = FillSurfaceBatch(sources, plan, workers);
    size_t first = 0;
    for (size_t i = 0; i < expected.size(); ++i) {
      const size_t group = expected[i];
      const auto& draw = plan.commands.at(i);
      const size_t count = batch == 0 ? maxVertices : 3;
      const int material = sources[group].supported ? 0 : -1;
      Check(draw.command.firstIndex == first && draw.command.indexCount == count &&
                draw.command.instanceCount == 1 && draw.command.vertexOffset == 0 &&
                draw.command.firstInstance == 0 && draw.meshIndex == i &&
                draw.materialIndex == material && plan.ids.at(i) == sources[group].ids,
            "incorrect draw record or picking IDs");
      for (size_t j = 0; j < count; ++j) {
        const float x = float(group == 0 && batch == 1 ? maxVertices + j : j);
        const Vertex expectedVertex{
            {-2 * x, 8, 3}, {-1, 1, 1}, {-2, 4, 0, 1}, {0, 1}, {1, 0}, material, 0};
        const auto v = std::bit_cast<Vertex>(data.vertices[first + j]);
        Check(v.position == expectedVertex.position &&
                  v.normal == expectedVertex.normal &&
                  v.tangent == expectedVertex.tangent &&
                  v.texCoord == expectedVertex.texCoord &&
                  v.texCoord1 == expectedVertex.texCoord1 && v.material == material &&
                  v._padding == 0 && data.indices[first + j] == first + j,
              "incorrect transformed corner or index");
      }
      first += count;
    }
    ++batch;
  });
  Check(batch == 3, "missing batch");
  size_t singleDraws = 0;
  PlanSurfaceBatches(sources, corners.size(), 1, 4, [&](const SurfaceBatchPlan& plan) {
    Check(plan.commands.size() == 1 && plan.groups[0] == singleDraws++,
          "incorrect draw limit");
  });
  Check(singleDraws == 3, "missing draw");
}
}  // namespace

int main() {
  CheckGeometry();
  CheckImportedGeometry();
  for (size_t workers : {1, 4, 8}) CheckBatching(workers);
}
