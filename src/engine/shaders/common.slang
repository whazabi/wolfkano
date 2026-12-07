#ifndef SHADER_INDIRECT_COMMON_SLANG
#define SHADER_INDIRECT_COMMON_SLANG

// Batch vertices: a float3 position stream and this attribute stream
// (SurfaceAttributes in SurfaceVertex.h).
struct SurfaceAttributes {
  uint normal;   // Octahedral, two snorm16
  uint tangent;  // Octahedral, two 15-bit; bit 30: negative handedness
  float2 uv;
};

struct Vertex {
  float3 position;
  float3 normal;
  float4 tangent;
  float2 uv;
};

float3 OctDecode(float2 e) {
  float3 v = float3(e, 1.0 - abs(e.x) - abs(e.y));
  const float t = max(-v.z, 0.0);
  v.x += v.x >= 0.0 ? -t : t;
  v.y += v.y >= 0.0 ? -t : t;
  return normalize(v);
}

float2 OctEncode(float3 v) {
  const float sum = abs(v.x) + abs(v.y) + abs(v.z);
  if (!(sum > 0.0)) return float2(0.0);
  v /= sum;
  float2 p = v.xy;
  if (v.z < 0.0)
    p = (1.0 - abs(p.yx)) * float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
  return p;
}

float3 UnpackNormal(uint packed) {
  const int2 bits = int2(int(packed << 16) >> 16, int(packed) >> 16);
  return OctDecode(max(float2(bits) / 32767.0, -1.0));
}

uint PackNormal(float3 normal) {
  const int2 bits = int2(round(clamp(OctEncode(normal), -1.0, 1.0) * 32767.0));
  return (uint(bits.x) & 0xffffu) | (uint(bits.y) << 16);
}

// Each 15-bit component stores round(x * 16383) + 16383.
float4 UnpackTangent(uint packed) {
  const float2 bits = float2(packed & 0x7fffu, (packed >> 15) & 0x7fffu);
  const float2 e = clamp((bits - 16383.0) / 16383.0, -1.0, 1.0);
  return float4(OctDecode(e), (packed & (1u << 30)) != 0 ? -1.0 : 1.0);
}

uint PackTangent(float4 tangent) {
  const uint2 bits = uint2(int2(round(clamp(OctEncode(tangent.xyz), -1.0, 1.0) * 16383.0)) + 16383);
  return bits.x | (bits.y << 15) | (tangent.w < 0.0 ? 1u << 30 : 0u);
}

// SurfaceDrawCommand in MeshData.h. Commands are sorted by bin (one bin per
// G-buffer shader); meshId indexes the per-draw arrays and materialIndex is
// the material record's byte offset / 16 (-1: none).
struct IndirectDrawDataAndMeshData {
  uint indexCount;
  uint instanceCount;
  uint firstIndex;
  uint vertexOffset;
  uint firstInstance;
  uint meshId;
  int materialIndex;
  uint bin;
};

// The first 64 bytes of every material record (MaterialHeader in MeshData.h);
// the material shader's parameter block starts at paramOffset.
// flags: kMaterialFlag* in MeshData.h.
static const uint MATERIAL_FLAG_GENERATED_PARAMS = 1u << 0;
static const uint MATERIAL_FLAG_SHADOW_MASKED = 1u << 1;
static const uint MATERIAL_FLAG_TRANSMISSIVE = 1u << 2;
struct MaterialHeader {
  float4 baseColor;  // rgb; a: opacity
  float4 emission;   // rgb; a: metallic
  float roughness;
  uint flags;
  uint shaderKey;
  uint paramOffset;
  uint4 reserved;
};

// Parameter block of the default G-buffer shader (DefaultMaterialParams):
// batch-local texture indices (-1: none) and sampler-table indices, in the
// order base color, metallic-roughness, normal, emissive.
struct DefaultMaterialParams {
  int4 textures;
  uint4 samplers;
};

struct TransformsData {
  column_major float4x4 model;
  column_major float4x4 view;
  column_major float4x4 projection;
  column_major float4x4 prevView;
  column_major float4x4 jitterMat;
};

struct MeshBboxData {
  float4 center;
  float4 extents;
};

// Per-draw object-to-world transforms (DrawTransform in MeshData.h), indexed by
// the draw record's meshId. Batches store object-space vertices.
struct DrawTransform {
  column_major float4x4 model;
  column_major float4x4 normal;  // Inverse transpose of the upper 3x3
  float4 handedness;             // x: -1 for mirroring transforms
};

#ifndef MESH_TYPES_ONLY

// --- BINDINGS ---

[[vk::binding(0, 0)]]
ConstantBuffer<TransformsData> MVP;

[[vk::binding(0, 1)]]
Texture2D BindlessImage2D[];

// Fixed sampler table (SamplerTable.h): address mode u x v x filter.
static const uint SAMPLER_ADDRESS_REPEAT = 0;
static const uint SAMPLER_ADDRESS_CLAMP = 1;
static const uint SAMPLER_ADDRESS_MIRROR = 2;
static const uint SAMPLER_ADDRESS_BORDER = 3;
static const uint SAMPLER_FILTER_LINEAR = 0;
static const uint SAMPLER_FILTER_NEAREST = 1;
static const uint SAMPLER_TABLE_SIZE = 32;

uint samplerIndex(uint addressU, uint addressV, uint filter) {
  return (addressU * 4 + addressV) * 2 + filter;
}

[[vk::binding(0, 2)]]
SamplerState BindlessSampler[SAMPLER_TABLE_SIZE];

[[vk::binding(0, 3)]]
ByteAddressBuffer bindlessBuffers[5];

[[vk::binding(2, 3)]]
StructuredBuffer<DrawTransform> drawTransforms;

static const int POSITION_INDEX = 0;
static const int INDICES_INDEX = 1;
static const int INDIRECT_DRAW_INDEX = 2;
static const int MATERIAL_DATA_INDEX = 3;
static const int ATTRIBUTE_INDEX = 4;

// --- HELPER FUNCTIONS ---

float3 LoadPosition(uint vertexId) {
  return asfloat(bindlessBuffers[POSITION_INDEX].Load3(vertexId * 12));
}

Vertex LoadVertexFromBuffer(uint vertexId) {
  const SurfaceAttributes attributes =
      bindlessBuffers[ATTRIBUTE_INDEX].Load<SurfaceAttributes>(vertexId * 16);
  Vertex vertex;
  vertex.position = LoadPosition(vertexId);
  vertex.normal = UnpackNormal(attributes.normal);
  vertex.tangent = UnpackTangent(attributes.tangent);
  vertex.uv = attributes.uv;
  return vertex;
}

uint LoadIndexFromBuffer(uint indexId) {
  return bindlessBuffers[INDICES_INDEX].Load<uint>(indexId * sizeof(uint));
}

IndirectDrawDataAndMeshData LoadIndirectData(uint drawId) {
  return bindlessBuffers[INDIRECT_DRAW_INDEX].Load<IndirectDrawDataAndMeshData>(
      drawId * sizeof(IndirectDrawDataAndMeshData));
}

DrawTransform LoadDrawTransform(uint meshId) {
  return drawTransforms[meshId];
}

MaterialHeader LoadMaterialHeader(int materialIndex) {
  return bindlessBuffers[MATERIAL_DATA_INDEX].Load<MaterialHeader>(uint(materialIndex) *
                                                                   16);
}

DefaultMaterialParams LoadDefaultMaterialParams(uint paramOffset) {
  return bindlessBuffers[MATERIAL_DATA_INDEX].Load<DefaultMaterialParams>(paramOffset);
}

#endif  // MESH_TYPES_ONLY

#endif 
