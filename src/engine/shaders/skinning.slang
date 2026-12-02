// Linear blend skinning of batch vertices in place. Mirrors UsdSkelImaging's
// points computation: blend shapes on rest points, then the weighted sum of
// joint matrices, which already include geomBind and skel-to-object transforms.
// Engine/Skinning.h holds the CPU reference.

#define MESH_TYPES_ONLY
#include "common.slang"

struct SkinningConstants {
  uint count;                 // Vertices in this dispatch
  uint source;                // First vertex within the group's geometry
  uint destination;           // First batch vertex
  uint stride;                // Influences per point; 0 = rest pose plus blend shapes
  uint flags;                 // 1: one influence set shared by all points
  uint poseOffset;            // Bytes into pose: JointBytes per joint
  uint weightOffset;          // Bytes into pose: one float per blend shape
  uint weightCount;
  uint vertexPointsOffset;    // Bytes into skin: uint point per vertex
  uint influencesOffset;      // Bytes into skin: float2 (joint, weight)
  uint rangesOffset;          // Bytes into skin: int2 per point
  uint rangeCount;
  uint offsetsOffset;         // Bytes into skin: float4 (xyz, shape index)
  uint jointCount;
  uint restAttributesOffset;  // Bytes into skin: SurfaceAttributes per vertex
  uint attributesOffset;      // Bytes into vertices: the batch attribute stream
};

// Per joint: object matrix columns 0..3, then normal matrix columns 0..2.
static const uint JointBytes = 112;
static const uint PositionBytes = 12;
static const uint AttributeBytes = 16;  // SurfaceAttributes

[[vk::binding(0, 0)]] ByteAddressBuffer pose;
// Rest positions first, then the sections addressed by the offsets.
[[vk::binding(0, 1)]] ByteAddressBuffer skin;
// The batch vertex buffer: positions, then attributes at attributesOffset.
[[vk::binding(0, 2)]] RWByteAddressBuffer vertices;

[[vk::push_constant]] ConstantBuffer<SkinningConstants> constants;

float4 PoseColumn(uint joint, uint column) {
  return asfloat(pose.Load4(constants.poseOffset + joint * JointBytes + column * 16));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 globalID : SV_DispatchThreadID) {
  const uint index = globalID.x;
  if (index >= constants.count) return;
  const uint vertex = constants.source + index;
  float3 position = asfloat(skin.Load3(vertex * PositionBytes));
  const uint2 packed = skin.Load2(constants.restAttributesOffset + vertex * AttributeBytes);
  float3 normal = UnpackNormal(packed.x);
  float4 tangent = UnpackTangent(packed.y);
  const uint point = skin.Load(constants.vertexPointsOffset + vertex * 4);

  if (point < constants.rangeCount) {
    const int2 range = asint(skin.Load2(constants.rangesOffset + point * 8));
    for (int i = range.x; i < range.y; ++i) {
      const float4 offset = asfloat(skin.Load4(constants.offsetsOffset + uint(i) * 16));
      const uint shape = uint(offset.w);
      if (shape < constants.weightCount)
        position += offset.xyz * asfloat(pose.Load(constants.weightOffset + shape * 4));
    }
  }

  if (constants.stride > 0) {
    const uint first = (constants.flags & 1) != 0 ? 0 : point * constants.stride;
    float3 p = 0, n = 0, t = 0;
    for (uint k = 0; k < constants.stride; ++k) {
      const float2 influence =
          asfloat(skin.Load2(constants.influencesOffset + (first + k) * 8));
      const float weight = influence.y;
      if (weight == 0.0 || influence.x < 0.0) continue;
      const uint joint = uint(influence.x);
      if (joint >= constants.jointCount) continue;
      const float4 c0 = PoseColumn(joint, 0), c1 = PoseColumn(joint, 1),
                   c2 = PoseColumn(joint, 2), c3 = PoseColumn(joint, 3);
      const float4 n0 = PoseColumn(joint, 4), n1 = PoseColumn(joint, 5),
                   n2 = PoseColumn(joint, 6);
      p += weight * (c0.xyz * position.x + c1.xyz * position.y + c2.xyz * position.z + c3.xyz);
      n += weight * (n0.xyz * normal.x + n1.xyz * normal.y + n2.xyz * normal.z);
      t += weight * (c0.xyz * tangent.x + c1.xyz * tangent.y + c2.xyz * tangent.z);
    }
    position = p;
    normal = dot(n, n) > 1e-20 ? normalize(n) : normal;
    tangent.xyz = dot(t, t) > 1e-20 ? normalize(t) : tangent.xyz;
  }

  // The UV half of the attributes keeps its rest value.
  const uint destination = constants.destination + index;
  vertices.Store3(destination * PositionBytes, asuint(position));
  vertices.Store2(constants.attributesOffset + destination * AttributeBytes,
                  uint2(PackNormal(normal), PackTangent(tangent)));
}
