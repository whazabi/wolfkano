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

struct MeshBboxData {
    float4 center;
    float4 extents;
};

struct ViewData
{
    float4 frustumPlanes[6];
};

struct CullingPushConstants
{
    uint count;
    uint binCount;
};

// ------------------------------------------------------------------
// Bindings - Using separate descriptor sets to avoid conflicts
// ------------------------------------------------------------------

// Set 0: Mesh BBox (ReadOnly)
[[vk::binding(0, 0)]]
StructuredBuffer<MeshBboxData> meshBboxDatas;

// Set 1: Input Indirect Draws (ReadOnly)
[[vk::binding(0, 1)]]
StructuredBuffer<IndirectDrawDataAndMeshData> inputIndirectDraws;

// Set 2: Output Indirect Draws (WriteOnly)
[[vk::binding(0, 2)]]
RWStructuredBuffer<IndirectDrawDataAndMeshData> outputIndirectDraws;

// Set 3: per bin the visible count, then (from binCount on) the bin's first slot
[[vk::binding(0, 3)]]
RWStructuredBuffer<uint> outputDrawCount;

// Set 4: Camera Frustum (Uniform)
[[vk::binding(0, 4)]]
ConstantBuffer<ViewData> viewData;

// Push Constants
[[vk::push_constant]]
ConstantBuffer<CullingPushConstants> cullData;

// ------------------------------------------------------------------
// Logic
// ------------------------------------------------------------------

bool isVisible(uint id) {
    MeshBboxData bbox = meshBboxDatas[id];
    float3 center = bbox.center.xyz;
    float3 extents = bbox.extents.xyz;

    // Optimized frustum culling with early exits
    // Test planes in order of most likely to cull first

    // Near plane (index 4) - most likely to cull
    float4 plane = viewData.frustumPlanes[4];
    float dist = dot(center, plane.xyz) + plane.w;
    float extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return false;

    // Far plane (index 5)
    plane = viewData.frustumPlanes[5];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return false;

    // Left plane (index 0)
    plane = viewData.frustumPlanes[0];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return false;

    // Right plane (index 2)
    plane = viewData.frustumPlanes[2];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return false;

    // Bottom plane (index 1)
    plane = viewData.frustumPlanes[1];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return false;

    // Top plane (index 3)
    plane = viewData.frustumPlanes[3];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return false;

    return true;
}

[shader("compute")]
[numthreads(256, 1, 1)]
void main(uint3 globalID : SV_DispatchThreadID)
{
    uint index = globalID.x;
    if (index >= cullData.count) return;
    IndirectDrawDataAndMeshData draw = inputIndirectDraws[index];
    // Bounds are indexed by meshId: sorting by bin moves commands, not meshes.
    if (draw.instanceCount == 0 || !isVisible(draw.meshId)) return;
    uint outputIndex;
    InterlockedAdd(outputDrawCount[draw.bin], 1, outputIndex);
    outputIndirectDraws[outputDrawCount[cullData.binCount + draw.bin] + outputIndex] = draw;
}
