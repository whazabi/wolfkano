#include "common.slang"

struct IndirectDrawCount
{
    uint count;
};

struct ViewData
{
    float4 frustumPlanes[6];
};

struct PushConstants
{
    uint count;
};

// ------------------------------------------------------------------
// Bindings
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
ConstantBuffer<PushConstants> pushConst;

// ------------------------------------------------------------------
// Logic
// ------------------------------------------------------------------

[shader("compute")]
[numthreads(256, 1, 1)]
void main(uint3 globalID : SV_DispatchThreadID)
{
    uint id = globalID.x;

    // Boundary check
    if (id == 0) {
      outDrawCount[0].count = 0;
    }
    // Load Bounding Box
    MeshBboxData bbox = meshBboxDatas[id];
    float3 center = bbox.center.xyz;
    float3 extents = bbox.extents.xyz;

    // Frustum Culling Loop
    // We check against 6 planes. If outside ANY plane, we discard.
    // Logic: dot(center, plane) + plane.w is distance to plane.
    // If distance + radius < 0, it's fully behind the plane.
    bool visible = true;

    // Unroll for performance (6 iterations is small)
    [unroll]
    for (int i = 0; i < 6; ++i)
    {
        float4 plane = viewData.frustumPlanes[i];
        
        // Calculate effective radius of the box along the plane normal
        float radius = dot(abs(plane.xyz), extents);
        
        // Distance from box center to plane
        float dist = dot(center, plane.xyz) + plane.w;

        // If box is completely on the negative side of the plane
        if (dist + radius < 0.0)
        {
            visible = false;
            break;
        }
    }

    // If visible, append to output buffer
    if (visible)
    {
        // Atomic Add to get a unique index in the output list
        uint outIndex;
        InterlockedAdd(outDrawCount[0].count, 1, outIndex);

        // Copy command from input to output
        outputIndirectDraws[outIndex] = inputIndirectDraws[id];
    }
}
