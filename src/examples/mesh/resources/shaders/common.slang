static const int VERTEX_INDEX = 0;
static const int INDICES_INDEX = 1;
static const int INDIRECT_DRAW_INDEX = 2;
static const int MATERIAL_DATA = 3;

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

struct VertexBuffer {
  Vertex vertices[];
};

struct Transforms {
  float4x4 model;
  float4x4 view;
  float4x4 projection;
  float4x4 prevView;
  float4x4 jitter;
};

layout(set = 0, binding = 0) ConstantBuffer<Transforms> MVP;
layout(set = 1, binding = 0) StructuredBuffer<VertexBuffer> vertexAlias[4];

