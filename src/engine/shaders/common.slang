#ifndef SHADER_INDIRECT_COMMON_SLANG
#define SHADER_INDIRECT_COMMON_SLANG

struct Vertex {
  float posX;
  float posY;
  float posZ;
  float normalX;
  float normalY;
  float normalZ;
  float tangentX;
  float tangentY;
  float tangentZ;
  float tangentW;
  float uvX;
  float uvY;
  float uvX1;
  float uvY1;
  int material;

  uint _padding;  // for 16 byte alignment
};

struct IndirectDrawDataAndMeshData {
  uint indexCount;
  uint instanceCount;
  uint firstIndex;
  uint vertexOffset;
  uint firstInstance;
  uint meshId;
  int materialIndex;
};

struct MaterialData {
  int basecolorIndex;
  int basecolorSamplerIndex;
  int metallicRoughnessIndex;
  int metallicRoughnessSamplerIndex;
  int normalIndex;
  int normalSamplerIndex;
  int emissiveIndex;
  int emissiveSamplerIndex;
  float metallicFactor;
  float roughnessFactor;
  float2 padding;
  float4 basecolor;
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

[[vk::binding(0, 2)]]
SamplerState BindlessSampler[];

[[vk::binding(0, 3)]]
ByteAddressBuffer bindlessBuffers[4];

[[vk::binding(2, 3)]]
StructuredBuffer<DrawTransform> drawTransforms;

static const int VERTEX_INDEX = 0;
static const int INDICES_INDEX = 1;
static const int INDIRECT_DRAW_INDEX = 2;
static const int MATERIAL_DATA_INDEX = 3;

// --- HELPER FUNCTIONS ---

Vertex LoadVertexFromBuffer(uint vertexId) {
  return bindlessBuffers[VERTEX_INDEX].Load<Vertex>(vertexId * sizeof(Vertex));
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

MaterialData LoadMaterialData(int materialIndex) {
  return bindlessBuffers[MATERIAL_DATA_INDEX].Load<MaterialData>(materialIndex *
                                                                 sizeof(MaterialData));
}

#endif  // MESH_TYPES_ONLY

#endif 
