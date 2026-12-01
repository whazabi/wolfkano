// Keep the capacity and layout in sync with Renderer.h and FrameData.h.
static const int maxLights = 16;
struct Lights {
    float4 position, direction, color, cone;
    // Light size in shadow UV, shadow near and far distances, filter mode.
    float4 shadow;
    column_major float4x4 shadowVp[6];
};
struct Dome {
    // World to dome texture space.
    column_major float4x4 rotation;
    // Radiance scale RGB, world probe mip count (0 without an active dome).
    float4 scaleMips;
    // Background enable.
    float4 flags;
    // Residual irradiance spherical harmonics, in dome space.
    float4 irradiance[9];
};
struct Frame {
    column_major float4x4 view;
    float4 camera;
    // Forward-depth export, shadow enable, output clear depth, scene scale.
    float4 settings;
    float4 ambientCount;
    Lights lights[maxLights];
    // NDC to camera-relative world space (projection * view without translation)^-1.
    column_major float4x4 inverseViewRotationProjection;
    Dome dome;
    // X: temporal noise index, which changes every TAA frame.
    float4 noise;
};
#ifndef FRAME_BINDING
#define FRAME_BINDING 7
#endif
[[vk::binding(FRAME_BINDING, 0)]] ConstantBuffer<Frame> frame;
