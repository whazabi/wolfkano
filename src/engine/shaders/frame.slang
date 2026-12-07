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
    // X: temporal noise index, which changes every TAA frame. YZ: the
    // G-buffer's TAA jitter in NDC.
    float4 noise;
    // Camera-relative world space to clip space, unjittered.
    column_major float4x4 viewRotationProjection;
};
#ifndef FRAME_BINDING
#define FRAME_BINDING 7
#endif
[[vk::binding(FRAME_BINDING, 0)]] ConstantBuffer<Frame> frame;

// The camera depth buffer's clear value: background pixels keep it. With a
// forward-depth export (settings.x) the camera still renders reversed depth.
float cameraClearDepth() {
  return frame.settings.x != 0.0 ? 1.0 - frame.settings.z : frame.settings.z;
}

bool isBackgroundDepth(float depth) {
  return depth == cameraClearDepth();
}

// World position of a pixel from its camera depth. uv is the pixel center in
// [0, 1]; the negative-height viewport maps the top row to NDC Y = 1. The
// inverse is camera-relative, so large world coordinates keep their precision.
float3 worldPositionFromDepth(float2 uv, float depth) {
  float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0) - frame.noise.yz;
  float4 p = mul(frame.inverseViewRotationProjection, float4(ndc, depth, 1.0));
  return frame.camera.xyz + p.xyz / p.w;
}

// Pixel UV in [0, 1] of a camera-relative clip position: the inverse of
// worldPositionFromDepth's mapping, with the G-buffer's jitter added back.
float2 uvFromClip(float4 clip) {
  const float2 ndc = clip.xy / clip.w + frame.noise.yz;
  return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

// Clip position of a world point (w = 1) or of a direction toward infinity (w = 0).
float4 clipFromWorld(float3 p, float w) {
  return mul(frame.viewRotationProjection, float4(w != 0.0 ? p - frame.camera.xyz : p, w));
}

// How far worldPositionFromDepth may be from the rasterized surface: the
// camera depth carries float rounding of a few ulps (measured up to about
// 3e-6 relative on the Bistro), which moves the position along the view
// ray. Unprojecting a depth that far off gives the distance for perspective
// and orthographic cameras alike.
float worldPositionError(float2 uv, float depth) {
  return length(worldPositionFromDepth(uv, depth) -
                worldPositionFromDepth(uv, depth * (1.0 - 4e-6)));
}
