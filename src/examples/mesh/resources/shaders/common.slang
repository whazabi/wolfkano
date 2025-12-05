#ifndef SHADER_INDIRECT_COMMON_SLANG
#define SHADER_INDIRECT_COMMON_SLANG

// MATCH C++ STRUCT LAYOUT EXACTLY
struct Vertex
{
    float posX; float posY; float posZ;             // 12 bytes
    float normalX; float normalY; float normalZ;    // 12 bytes
    float tangentX; float tangentY; float tangentZ; float tangentW; // 16 bytes
    float uvX; float uvY;                           // 8 bytes
    float uvX1; float uvY1;                         // 8 bytes
    int material;                                   // 4 bytes
    
    // --- CRITICAL FIX ---
    // We explicitly add padding to match the C++ struct size (64 bytes).
    // Without this, sizeof(Vertex) is 60, causing a memory offset drift.
    uint _padding;                                  // 4 bytes
};
// Total Size: 64 Bytes

// ... [Keep other structs: IndirectDrawDataAndMeshData, etc.] ...
struct IndirectDrawDataAndMeshData {
  uint indexCount; uint instanceCount; uint firstIndex; uint vertexOffset; uint firstInstance;
  uint meshId; int materialIndex;
};

struct MaterialData {
  int basecolorIndex; int basecolorSamplerIndex; int metallicRoughnessIndex; int metallicRoughnessSamplerIndex;
  int normalIndex; int normalSamplerIndex; int emissiveIndex; int emissiveSamplerIndex;
  float metallicFactor; float roughnessFactor; float2 padding; float4 basecolor;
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

// Use ByteAddressBuffer for raw access
[[vk::binding(0, 3)]]
ByteAddressBuffer bindlessBuffers[];

static const int VERTEX_INDEX = 0; 

// --- HELPER FUNCTION ---

Vertex LoadVertexFromBuffer(uint bufferIndex, uint vertexId)
{
    // Now safe: sizeof(Vertex) is 64 on both CPU and GPU.
    return bindlessBuffers[bufferIndex].Load<Vertex>(vertexId * sizeof(Vertex));
}

#endif
