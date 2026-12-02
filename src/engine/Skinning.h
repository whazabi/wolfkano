#pragma once

#include <algorithm>
#include <glm/glm.hpp>
#include <span>
#include <vector>

#include "RenderScene.h"

namespace whzengine {

// Blend shape offset of one rest point, as applied by shaders/skinning.slang.
inline glm::vec3 BlendShapeOffset(const RenderSkin& skin, const RenderPose& pose,
                                  size_t point) {
  glm::vec3 offset(0);
  if (point >= skin.blendShapeOffsetRanges.size()) return offset;
  const glm::ivec2 range = skin.blendShapeOffsetRanges[point];
  for (int i = range.x; i < range.y; ++i) {
    const glm::vec4 o = skin.blendShapeOffsets[size_t(i)];
    const size_t shape = size_t(o.w);
    if (shape < pose.blendShapeWeights.size())
      offset += glm::vec3(o) * pose.blendShapeWeights[shape];
  }
  return offset;
}

// CPU reference of the GPU skinning pass: blend shapes, then linear blend
// skinning into object space. Matches UsdSkelImaging's points computation.
inline std::vector<glm::vec3> SkinPoints(std::span<const glm::vec3> rest,
                                         const RenderSkin& skin, const RenderPose& pose) {
  std::vector<glm::vec3> out(rest.begin(), rest.end());
  const size_t stride = size_t(std::max(skin.influencesPerPoint, 0));
  for (size_t point = 0; point < out.size(); ++point) {
    const glm::vec3 p = out[point] + BlendShapeOffset(skin, pose, point);
    if (stride == 0) {
      out[point] = p;
      continue;
    }
    const size_t first = skin.constantInfluences ? 0 : point * stride;
    glm::vec3 skinned(0);
    for (size_t k = 0; k < stride && first + k < skin.influences.size(); ++k) {
      const glm::vec2 influence = skin.influences[first + k];
      if (influence.y == 0 || influence.x < 0 || size_t(influence.x) >= pose.joints.size())
        continue;
      skinned += glm::vec3(pose.joints[size_t(influence.x)] * glm::vec4(p, 1)) * influence.y;
    }
    out[point] = skinned;
  }
  return out;
}

// Object-space box containing every posed point: the rest box grown by blend
// shape reach, transformed by each influencing joint. Skinned points are convex
// combinations of the per-joint transforms, so the union bounds them.
inline void PosedBounds(const RenderSkin& skin, const RenderPose& pose, glm::vec3 center,
                        glm::vec3 extents, glm::vec3& outCenter, glm::vec3& outExtents) {
  const glm::vec3 lo = center - extents - skin.blendShapeReach,
                  hi = center + extents + skin.blendShapeReach;
  if (skin.influencesPerPoint <= 0 || skin.joints.empty()) {
    outCenter = (lo + hi) * .5f;
    outExtents = (hi - lo) * .5f;
    return;
  }
  glm::vec3 low(1e30f), high(-1e30f);
  for (uint32_t joint : skin.joints) {
    if (joint >= pose.joints.size()) continue;
    const glm::mat4& m = pose.joints[joint];
    for (int corner = 0; corner < 8; ++corner) {
      const glm::vec3 p(corner & 1 ? hi.x : lo.x, corner & 2 ? hi.y : lo.y,
                        corner & 4 ? hi.z : lo.z);
      const glm::vec3 q(m * glm::vec4(p, 1));
      low = glm::min(low, q);
      high = glm::max(high, q);
    }
  }
  if (low.x > high.x) low = lo, high = hi;
  outCenter = (low + high) * .5f;
  outExtents = (high - low) * .5f;
}

}  // namespace whzengine
