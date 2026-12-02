#pragma once

#include <cmath>
#include <cstring>
#include <limits>

#include "RenderScene.h"
#include "SurfaceVertex.h"

namespace whzengine::detail {
// Triangles whose indices reference only [firstVertex, firstVertex + vertexCount).
// A part is the unit of batching, so it fits a single batch's buffers.
struct GeometryPart {
  uint32_t firstIndex = 0, indexCount = 0, firstVertex = 0, vertexCount = 0;
  bool operator==(const GeometryPart&) const = default;
};
struct GeometryLimits {
  size_t vertices = std::numeric_limits<uint32_t>::max();
  size_t indices = std::numeric_limits<uint32_t>::max();
};
// Indexed object-space surface. Corners sharing a point, normal, UV and
// tangent share a vertex.
struct Geometry {
  std::vector<glm::vec3> positions;
  std::vector<SurfaceAttributes> attributes;
  std::vector<uint32_t> indices;       // Into the vertex arrays, three per triangle.
  std::vector<uint32_t> vertexPoints;  // Source point of each vertex (for skinning).
  std::vector<GeometryPart> parts;
  std::shared_ptr<const RenderGeometry> owner;
  glm::vec3 center{0}, extents{0};
  size_t VertexCount() const { return positions.size(); }
};

namespace geometry {
struct Corner {
  glm::vec3 normal;
  glm::vec4 tangent;
  glm::vec2 texCoord;
  bool generated;  // Tangent from the triangle's UV basis, not authored.
};
inline bool SameBits(const auto& a, const auto& b) {
  return std::memcmp(&a, &b, sizeof(a)) == 0;
}
// Corners weld when every attribute matches bit for bit. Generated tangents
// are averaged afterwards, so they only need the same handedness.
inline bool Welds(const Corner& a, const Corner& b) {
  if (!SameBits(a.normal, b.normal) || !SameBits(a.texCoord, b.texCoord) ||
      a.generated != b.generated)
    return false;
  return a.generated ? (a.tangent.w < 0) == (b.tangent.w < 0)
                     : SameBits(a.tangent, b.tangent);
}
inline glm::vec3 Perpendicular(const glm::vec3& n) {
  return glm::normalize(
      glm::cross(std::abs(n.z) < .9f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0), n));
}
}  // namespace geometry

// uvNames[0] selects the UV set the G-buffer samples. uvNames[1] stays part of
// the cache key; no shader reads a second set.
inline std::shared_ptr<Geometry> BuildGeometry(
    const std::shared_ptr<const RenderGeometry>& source,
    const std::array<std::string, 2>& uvNames, std::span<const uint32_t> corners,
    const GeometryLimits& limits = {}) {
  using geometry::Corner;
  auto out = std::make_shared<Geometry>();
  out->owner = source;
  const auto& g = *source;
  std::span<const glm::vec2> uvs;
  bool useVertexUv = false;
  if (auto it = g.cornerUvs.find(uvNames[0]); it != g.cornerUvs.end())
    uvs = it->second;
  else
    useVertexUv = uvNames[0] == "st";
  const bool interleaved = !g.vertices.empty();
  const size_t triangles = corners.size() / 3;

  // Corner attributes, with tangents generated per triangle where none are authored.
  std::vector<Corner> attributes(triangles * 3);
  for (size_t k = 0; k < attributes.size(); ++k) {
    const auto i = corners[k];
    const auto index = g.indices[i];
    Corner& c = attributes[k];
    c.texCoord = glm::vec2(0);
    if (interleaved) {
      const auto& vertex = g.vertices[index];
      c.normal = vertex.normal;
      c.tangent = vertex.tangent;
      if (useVertexUv) c.texCoord = vertex.texCoord;
    } else {
      c.normal = index < g.normals.size() ? g.normals[index] : glm::vec3(0, 0, 1);
      c.tangent = index < g.tangents.size() ? g.tangents[index] : glm::vec4(0);
    }
    if (i < g.cornerNormals.size()) c.normal = g.cornerNormals[i];
    if (i < g.cornerTangents.size()) c.tangent = g.cornerTangents[i];
    if (i < uvs.size()) c.texCoord = uvs[i];
    c.generated = !(glm::length(glm::vec3(c.tangent)) > 1e-6f && std::abs(c.tangent.w) > 0);
  }
  for (size_t t = 0; t < triangles; ++t) {
    Corner* c = &attributes[t * 3];
    const glm::vec3 p0 = g.point(g.indices[corners[t * 3]]);
    const glm::vec3 e1 = g.point(g.indices[corners[t * 3 + 1]]) - p0;
    const glm::vec3 e2 = g.point(g.indices[corners[t * 3 + 2]]) - p0;
    const glm::vec2 d1 = c[1].texCoord - c[0].texCoord, d2 = c[2].texCoord - c[0].texCoord;
    const float determinant = d1.x * d2.y - d1.y * d2.x;
    glm::vec3 tangent(0), bitangent(0);
    if (std::abs(determinant) > 1e-10f) {
      tangent = (e1 * d2.y - e2 * d1.y) / determinant;
      bitangent = (e2 * d1.x - e1 * d2.x) / determinant;
    }
    for (int j = 0; j < 3; ++j) {
      if (!c[j].generated) continue;
      const glm::vec3 n = glm::normalize(c[j].normal);
      glm::vec3 t3 = tangent - n * glm::dot(n, tangent);
      t3 = glm::length(t3) < 1e-6f ? geometry::Perpendicular(n) : glm::normalize(t3);
      c[j].tangent = glm::vec4(t3, glm::dot(glm::cross(n, t3), bitangent) < 0 ? -1 : 1);
    }
  }

  // Weld corners. Vertices of one point are chained newest first, so reaching a
  // vertex of an earlier part, which the current part may not reference, ends
  // the search.
  const size_t pointCount = interleaved ? g.vertices.size() : g.points.size();
  constexpr uint32_t none = std::numeric_limits<uint32_t>::max();
  std::vector<uint32_t> head(pointCount, none), next;
  std::vector<Corner> welded;
  out->indices.reserve(triangles * 3);
  GeometryPart part;
  auto closePart = [&] {
    part.indexCount = uint32_t(out->indices.size()) - part.firstIndex;
    part.vertexCount = uint32_t(welded.size()) - part.firstVertex;
    if (part.indexCount) out->parts.push_back(part);
    part = {uint32_t(out->indices.size()), 0, uint32_t(welded.size()), 0};
  };
  glm::vec3 lo(1e30f), hi(-1e30f);
  for (size_t t = 0; t < triangles; ++t) {
    if (welded.size() - part.firstVertex + 3 > limits.vertices ||
        out->indices.size() - part.firstIndex + 3 > limits.indices)
      closePart();
    for (int j = 0; j < 3; ++j) {
      const size_t k = t * 3 + j;
      const uint32_t point = g.indices[corners[k]];
      const Corner& corner = attributes[k];
      uint32_t vertex = head[point];
      while (vertex != none && vertex >= part.firstVertex &&
             !geometry::Welds(welded[vertex], corner))
        vertex = next[vertex];
      if (vertex == none || vertex < part.firstVertex) {
        vertex = uint32_t(welded.size());
        welded.push_back(corner);
        next.push_back(head[point]);
        head[point] = vertex;
        out->vertexPoints.push_back(point);
        const glm::vec3 position = g.point(point);
        out->positions.push_back(position);
        lo = glm::min(lo, position);
        hi = glm::max(hi, position);
      } else if (corner.generated) {
        welded[vertex].tangent += glm::vec4(glm::vec3(corner.tangent), 0);
      }
      out->indices.push_back(vertex);
    }
  }
  closePart();
  std::vector<Corner>().swap(attributes);

  out->attributes.resize(welded.size());
  for (size_t v = 0; v < welded.size(); ++v) {
    const Corner& c = welded[v];
    glm::vec4 tangent = c.tangent;
    if (c.generated) {
      // The average of the welded corners' unit tangents, orthogonal to the normal.
      const glm::vec3 n = glm::normalize(c.normal);
      glm::vec3 t3 = glm::vec3(tangent) - n * glm::dot(n, glm::vec3(tangent));
      t3 = glm::length(t3) < 1e-6f ? geometry::Perpendicular(n) : glm::normalize(t3);
      tangent = glm::vec4(t3, tangent.w < 0 ? -1 : 1);
    }
    out->attributes[v] = {PackNormal(c.normal), PackTangent(tangent), c.texCoord};
  }
  if (!out->positions.empty()) {
    out->center = (lo + hi) * .5f;
    out->extents = (hi - lo) * .5f;
  }
  return out;
}
}  // namespace whzengine::detail
