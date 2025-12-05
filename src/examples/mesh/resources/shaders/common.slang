    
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

// --- BINDINGS ---

[[vk::binding(0, 0)]]
ConstantBuffer<TransformsData> MVP;

[[vk::binding(0, 1)]]
Texture2D BindlessImage2D[];

[[vk::binding(0, 2)]]
SamplerState BindlessSampler[];

// Map all buffers at Set 3, Binding 0 to a generic ByteAddressBuffer array
// This handles the aliasing cleanly without compiler warnings.
[[vk::binding(0, 3)]]
ByteAddressBuffer bindlessBuffers[];

static const int VERTEX_INDEX = 0;
static const int INDICES_INDEX = 1;
static const int INDIRECT_DRAW_INDEX = 2;
static const int MATERIAL_DATA_INDEX = 3;

// --- HELPER FUNCTIONS ---

// Helper to load a Vertex from the bindless buffers safely
Vertex LoadVertexFromBuffer(uint bufferIndex, uint vertexId)
{
    // CRITICAL FIX: The C++ buffer is packed to 60 bytes (15 floats/ints).
    // Slang sizeof(Vertex) might pad to 64 bytes (16-byte alignment).
    // We force the stride to 60 to prevent memory access drift.
    const uint stride = 60; 
    return bindlessBuffers[bufferIndex].Load<Vertex>(vertexId * stride);
}

#endif

  