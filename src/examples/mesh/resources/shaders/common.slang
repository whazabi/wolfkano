static const int VERTEX_INDEX = 0;
static const int INDICES_INDEX = 1;
static const int INDIRECT_DRAW_INDEX = 2;
static const int MATERIAL_DATA_INDEX = 3;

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
};

struct MaterialData {
  int albedoIndex;
  int albedoSamplerIndex;
  int metallicRoughnessIndex;
  int metallicRoughnessSamplerIndex;
  int normalIndex;
  int normalSamplerIndex;
  int emissiveIndex;
  int emissiveSamplerIndex;
  float metallicFactor;
  float roughnessFactor;
  float2 padding;
  float4 albedoColor;
};

struct IndirectDrawMeshData {
  uint indexCount;
  uint instanceCount;
  uint firstIndex;
  uint vertexOffset;
  uint firstInstance;

  uint meshId;
  int materialIndex;
};

struct VertexBuffer {
  Vertex vertices[];
};

struct IndexBuffer {
  uint indices[];
};

struct MaterialBuffer {
  MaterialData materials[];
};

struct IndirectDrawAndMeshDataBuffer {
  IndirectDrawMeshData meshDraws[];
};

struct Transforms {
  float4x4 model;
  float4x4 view;
  float4x4 projection;
  float4x4 prevView;
  float4x4 jitter;
};

layout(set = 0, binding = 0) ConstantBuffer<Transforms> MVP;
layout(set = 1, binding = 0) Texture2D BindlessImage2D[];
layout(set = 2, binding = 0) SamplerState BindlessSampler[];
layout(set = 3, binding = 0) StructuredBuffer<VertexBuffer> vertexAlias[4];
layout(set = 3, binding = 0) StructuredBuffer<IndexBuffer> indexAlias[4];
layout(set = 3, binding = 0) StructuredBuffer<IndirectDrawAndMeshDataBuffer> indirectDrawAlias[4];
layout(set = 3, binding = 0) StructuredBuffer<MaterialBuffer> materialDataAlias[4];
