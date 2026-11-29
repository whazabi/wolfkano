#pragma once

#include <cmath>

#include "RenderScene.h"

namespace whzengine::detail {
struct Geometry {
  std::vector<Vertex> corners;
  std::shared_ptr<const RenderGeometry> owner;
  glm::vec3 center{0}, extents{0};
};
inline std::shared_ptr<Geometry> BuildGeometry(
    const std::shared_ptr<const RenderGeometry>& source,
    const std::array<std::string, 2>& uvNames, std::span<const uint32_t> corners) {
  auto out = std::make_shared<Geometry>();
  out->owner = source;
  const auto& g = *source;
  std::array<std::span<const glm::vec2>, 2> uvs{};
  std::array<bool, 2> useVertexUv{};
  for (size_t slot = 0; slot < uvs.size(); ++slot) {
    if (auto it = g.cornerUvs.find(uvNames[slot]); it != g.cornerUvs.end())
      uvs[slot] = it->second;
    else
      useVertexUv[slot] = uvNames[slot] == "st";
  }
  std::vector<Vertex> vertices;
  vertices.reserve(corners.size());
  const bool interleaved = !g.vertices.empty();
  glm::vec3 lo(1e30f), hi(-1e30f);
  for (auto i : corners) {
    const auto index = g.indices[i];
    Vertex v{};
    v.position = g.point(index);
    lo = glm::min(lo, v.position);
    hi = glm::max(hi, v.position);
    if (interleaved) {
      const auto& vertex = g.vertices[index];
      v.normal = vertex.normal;
      v.tangent = vertex.tangent;
      if (useVertexUv[0]) v.texCoord = vertex.texCoord;
      if (useVertexUv[1]) v.texCoord1 = vertex.texCoord;
    } else {
      v.normal = index < g.normals.size() ? g.normals[index] : glm::vec3(0, 0, 1);
      v.tangent = index < g.tangents.size() ? g.tangents[index] : glm::vec4(0);
    }
    if (i < g.cornerNormals.size()) v.normal = g.cornerNormals[i];
    if (i < g.cornerTangents.size()) v.tangent = g.cornerTangents[i];
    if (i < uvs[0].size()) v.texCoord = uvs[0][i];
    if (i < uvs[1].size()) v.texCoord1 = uvs[1][i];
    vertices.push_back(v);
  }
  // Preserve valid authored tangents. Generate a stable basis for other corners.
  for (size_t i = 0; i + 2 < vertices.size(); i += 3) {
    auto& a = vertices[i];
    auto& b = vertices[i + 1];
    auto& c = vertices[i + 2];
    auto e1 = b.position - a.position, e2 = c.position - a.position;
    auto d1 = b.texCoord - a.texCoord, d2 = c.texCoord - a.texCoord;
    float determinant = d1.x * d2.y - d1.y * d2.x;
    glm::vec3 tangent(0), bitangent(0);
    if (std::abs(determinant) > 1e-10f) {
      tangent = (e1 * d2.y - e2 * d1.y) / determinant;
      bitangent = (e2 * d1.x - e1 * d2.x) / determinant;
    }
    for (size_t j = 0; j < 3; ++j) {
      auto& v = vertices[i + j];
      if (glm::length(glm::vec3(v.tangent)) > 1e-6f && std::abs(v.tangent.w) > 0)
        continue;
      auto n = glm::normalize(v.normal);
      auto t = tangent - n * glm::dot(n, tangent);
      if (glm::length(t) < 1e-6f)
        t = glm::cross(std::abs(n.z) < .9f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0), n);
      t = glm::normalize(t);
      v.tangent = glm::vec4(t, glm::dot(glm::cross(n, t), bitangent) < 0 ? -1 : 1);
    }
  }
  out->corners = std::move(vertices);
  out->center = (lo + hi) * .5f;
  out->extents = (hi - lo) * .5f;
  return out;
}
}  // namespace whzengine::detail
