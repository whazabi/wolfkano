#include "frame.slang"
struct Command { uint indexCount, instanceCount, firstIndex; int vertexOffset; uint firstInstance; };
struct Bounds { float4 center, extents; };
[[vk::binding(0,0)]] StructuredBuffer<Command> inputDraws;
[[vk::binding(1,0)]] StructuredBuffer<Bounds> bounds;
[[vk::binding(2,0)]] RWStructuredBuffer<Command> outputDraws;
[shader("compute")]
[numthreads(256,1,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if(id.x >= uint(frame.viewport.z)) return;
    Bounds b=bounds[id.x];
    Command command=inputDraws[id.x];
    float4 r0=float4(frame.vp[0][0],frame.vp[0][1],frame.vp[0][2],frame.vp[0][3]);
    float4 r1=float4(frame.vp[1][0],frame.vp[1][1],frame.vp[1][2],frame.vp[1][3]);
    float4 r2=float4(frame.vp[2][0],frame.vp[2][1],frame.vp[2][2],frame.vp[2][3]);
    float4 r3=float4(frame.vp[3][0],frame.vp[3][1],frame.vp[3][2],frame.vp[3][3]);
    float4 planes[6]={r3+r0,r3+r1,r3-r0,r3-r1,r2,r3-r2};
    uint order[6]={4,5,0,2,1,3};
    for(uint i=0;i<6;++i) {
        float4 plane=planes[order[i]];
        if(dot(b.center.xyz,plane.xyz)+plane.w+dot(abs(plane.xyz),b.extents.xyz)<0) {
            command.instanceCount=0; break;
        }
    }
    outputDraws[id.x]=command;
}
