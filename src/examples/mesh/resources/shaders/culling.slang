struct IndirectDrawDataAndMeshData {
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    uint vertexOffset;
    uint firstInstance;
    uint meshId;
    int materialIndex;
};

struct MeshBboxData {
    float4 center;
    float4 extents;
};

struct IndirectDrawCount
{
    uint count;
};

struct ViewData
{
    float4 frustumPlanes[6];
};

struct CullingPushConstants
{
    uint count;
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

// Set 3: Output Draw Count (Read/Write for Atomic Add)
[[vk::binding(0, 3)]]
RWStructuredBuffer<IndirectDrawCount> outDrawCount;

// Set 4: Camera Frustum (Uniform)
[[vk::binding(0, 4)]]
ConstantBuffer<ViewData> viewData;

// Push Constants
[[vk::push_constant]]
ConstantBuffer<CullingPushConstants> cullData;

// ------------------------------------------------------------------
// Logic
// ------------------------------------------------------------------

void cullInvisibleMesh(uint id) {
    MeshBboxData bbox = meshBboxDatas[id];
    float3 center = bbox.center.xyz;
    float3 extents = bbox.extents.xyz;
    
    // Optimized frustum culling with early exits
    // Test planes in order of most likely to cull first
    
    // Near plane (index 4) - most likely to cull
    float4 plane = viewData.frustumPlanes[4];
    float dist = dot(center, plane.xyz) + plane.w;
    float extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return;
    
    // Far plane (index 5)
    plane = viewData.frustumPlanes[5];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return;
    
    // Left plane (index 0)
    plane = viewData.frustumPlanes[0];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return;
    
    // Right plane (index 2)
    plane = viewData.frustumPlanes[2];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return;
    
    // Bottom plane (index 1)
    plane = viewData.frustumPlanes[1];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return;
    
    // Top plane (index 3)
    plane = viewData.frustumPlanes[3];
    dist = dot(center, plane.xyz) + plane.w;
    extent = dot(abs(plane.xyz), extents);
    if (dist + extent < 0.0) return;

    // Object is visible - add to output
    uint index;
    InterlockedAdd(outDrawCount[0].count, 1, index);
    outputIndirectDraws[index] = inputIndirectDraws[id];
}

[shader("compute")]
[numthreads(256, 1, 1)]
void main(uint3 globalID : SV_DispatchThreadID)
{
    uint currentThreadId = globalID.x;
    
    if (currentThreadId == 0) {
        outDrawCount[0].count = 0;
    }
    
    // Single memory barrier instead of full pipeline barrier
    GroupMemoryBarrierWithGroupSync();

    if (currentThreadId < cullData.count) {
        cullInvisibleMesh(currentThreadId);
    }
}
