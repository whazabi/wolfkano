    
#ifndef SHADER_INDIRECT_COMMON_SLANG
#define SHADER_INDIRECT_COMMON_SLANG

struct Vertex
{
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

struct IndirectDrawDataAndMeshData
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    uint vertexOffset;
    uint firstInstance;

    uint meshId;
    int materialIndex;
};

struct MaterialData
{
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

struct MeshBboxData
{
    float4 center;
    float4 extents;
};

struct IndirectDrawCount
{
    uint count;
};

struct CullingPushConstants
{
    uint count;
};

struct TransformsData
{
    float4x4 model;
    float4x4 view;
    float4x4 projection;
    float4x4 prevView;
    float4x4 jitterMat;
};

// Layout: Set 0, Binding 0
[[vk::binding(0, 0)]]
ConstantBuffer<TransformsData> MVP;

// Layout: Set 1, Binding 0 - Bindless Textures
[[vk::binding(0, 1)]]
Texture2D BindlessImage2D[];

// Layout: Set 2, Binding 0 - Bindless Samplers
[[vk::binding(0, 2)]]
SamplerState BindlessSampler[];

// Layout: Set 3, Binding 0 - Storage Buffers (Aliased)
// In Slang/HLSL, 'readonly buffer' maps to StructuredBuffer<T>.
// Since your GLSL maps 4 different types to the same set/binding (aliasing),
// we define them as unbounded arrays at the same binding point.

[[vk::binding(0, 3)]]
StructuredBuffer<Vertex> vertexAlias[];

[[vk::binding(0, 3)]]
StructuredBuffer<uint> indexAlias[];

[[vk::binding(0, 3)]]
StructuredBuffer<IndirectDrawDataAndMeshData> indirectDrawAlias[];

[[vk::binding(0, 3)]]
StructuredBuffer<MaterialData> materialDataAlias[];

static const int VERTEX_INDEX = 0;
static const int INDICES_INDEX = 1;
static const int INDIRECT_DRAW_INDEX = 2;
static const int MATERIAL_DATA_INDEX = 3;

#endif

  