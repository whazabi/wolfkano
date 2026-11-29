// Native binding adapter. Reference default matrix layout is row-major;
// explicit column-major transforms consume GLM's column-major bytes.
struct Transforms {
    float4x4 viewProj;
    float4x4 viewProjInv;
    float4x4 viewInv;
};
struct Lights {
    float4 pos, dir, color, ambientColor;
    float4x4 VP;
    float innerConeAngle, outerConeAngle;
    float2 padding;
};
struct Frame {
    column_major float4x4 vp, inverseVp, shadowVp;
    float4 camera, viewport;
    // Forward-depth export, shadow enable, output clear depth, scene scale.
    float4 settings;
    column_major float4x4 view, projection, prevView;
    Transforms lightingCamera;
    Lights light;
};
#ifndef FRAME_BINDING
#define FRAME_BINDING 7
#endif
[[vk::binding(FRAME_BINDING, 0)]] ConstantBuffer<Frame> frame;
