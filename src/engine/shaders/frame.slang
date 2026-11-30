// Keep the capacity and layout in sync with Renderer.h and FrameData.h.
static const int maxLights = 16;
struct Lights {
    float4 position, direction, color, cone;
    column_major float4x4 shadowVp[6];
};
struct Frame {
    column_major float4x4 view;
    float4 camera;
    // Forward-depth export, shadow enable, output clear depth, scene scale.
    float4 settings;
    float4 ambientCount;
    Lights lights[maxLights];
    column_major float4x4 inverseViewProjection;
    // World to dome texture space.
    column_major float4x4 domeRotation;
    // Dome background radiance scale; w is unused.
    float4 dome;
    // Dome background enable, sRGB output encoding.
    float4 display;
};
#ifndef FRAME_BINDING
#define FRAME_BINDING 7
#endif
[[vk::binding(FRAME_BINDING, 0)]] ConstantBuffer<Frame> frame;
