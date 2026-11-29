#define FRAME_BINDING 4
#include "frame.slang"

// ------------------------------------------------------------------
// Inputs & Resources
// ------------------------------------------------------------------

struct PushConstant
{
    column_major float4x4 projection;
    uint2 resolution;
    uint frameIdx;
};

[[vk::push_constant]]
ConstantBuffer<PushConstant> pushConstant;

[[vk::binding(2, 0)]]
[[vk::image_format("rgba8")]]
RWTexture2D<float4> OutputSSAO;

[[vk::binding(3, 0)]]
Sampler2D<float4> gBufferSpecular;

[[vk::binding(0, 0)]]
Sampler2D<float4> gBufferPosition;

[[vk::binding(1, 0)]]
Sampler2D<float4> gBufferNormal;

// ------------------------------------------------------------------
// Settings
// ------------------------------------------------------------------

static const int   NUM_SAMPLES = 16;
static const float RADIUS      = 0.5;
static const float BIAS        = 0.025;
static const float MAGNITUDE   = 1.1;
static const float CONTRAST    = 1.2;

// ------------------------------------------------------------------
// Helpers
// ------------------------------------------------------------------

float2 ProjectToUV(float3 viewPos)
{
    float4 clipPos = mul(pushConstant.projection, float4(viewPos, 1.0));
    float3 ndc = clipPos.xyz / clipPos.w;
    float2 uv = ndc.xy * 0.5 + 0.5;

    // Geometry uses a negative-height Vulkan viewport.
    uv.y = 1.0 - uv.y;

    return uv;
}

float3 hash33(float3 p3)
{
	p3 = frac(p3 * float3(.1031, .1030, .0973));
    p3 += dot(p3, p3.yxz+33.33);
    return frac((p3.xxy + p3.yxx)*p3.zyx);
}

// ------------------------------------------------------------------
// Main
// ------------------------------------------------------------------

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    if (dispatchThreadID.x >= pushConstant.resolution.x ||
        dispatchThreadID.y >= pushConstant.resolution.y)
    {
        return;
    }

    int2 pixelPos = int2(dispatchThreadID.xy);
    float2 uv = (float2(pixelPos) + 0.5) / float2(pushConstant.resolution);

    float4 positionSample = gBufferPosition.SampleLevel(uv, 0);
    // The shared G-buffer stores world space and marks background with w=0.
    // RH view space looks down -Z; compare all depths in that same space.
    if (positionSample.w == 0)
    {
        OutputSSAO[pixelPos] = float4(1.0);
        return;
    }
    float3 position = mul(frame.view, positionSample).xyz;
    float3 geometricNormal = normalize(float3(gBufferSpecular.SampleLevel(uv, 0).ba,
                                               gBufferNormal.SampleLevel(uv, 0).a));
    float3 normal = normalize(mul((float3x3)frame.view, geometricNormal));

    // TBN Construction
    float3 randomVec = hash33(float3(pixelPos, pushConstant.frameIdx));
    randomVec.z = 0.0;
    randomVec = normalize(randomVec * 2.0 - 1.0);

    float3 tangent   = normalize(randomVec - normal * dot(randomVec, normal));
    float3 bitangent = cross(normal, tangent);
    float3x3 tbn     = float3x3(tangent, bitangent, normal);

    float occlusion = float(NUM_SAMPLES);

    for (int i = 0; i < NUM_SAMPLES; ++i)
    {
        float3 sampleDir = hash33(float3(i, pixelPos.xy));
        sampleDir = normalize(sampleDir * 2.0 - 1.0);

        // The sample is local to TBN; its hemisphere axis is local +Z.
        sampleDir.z = abs(sampleDir.z);

        float scale = float(i) / float(NUM_SAMPLES);
        scale = lerp(0.1, 1.0, scale * scale);
        sampleDir *= scale;

        float3 sampleOffset = mul(sampleDir, tbn) * RADIUS;
        float3 samplePos = position + sampleOffset;

        if (samplePos.z >= 0.0) continue;

        float2 offsetUV = ProjectToUV(samplePos);

        if (any(offsetUV < 0.0) || any(offsetUV >= 1.0)) continue;

        int2 offsetPixel = int2(offsetUV * float2(pushConstant.resolution));
        if (all(offsetPixel == pixelPos)) continue;
        float4 offsetWorldPosition = gBufferPosition.Load(int3(offsetPixel, 0));
        if (offsetWorldPosition.w == 0) continue;
        float3 worldDelta = offsetWorldPosition.xyz - positionSample.xyz;
        // Nearest sampling can land on the receiver plane on steep or distant
        // surfaces. Only geometry above that plane can occlude the hemisphere.
        if (dot(geometricNormal, worldDelta) <= BIAS) continue;

        // Compare relative depths to keep the bias independent of view distance.
        // In RH view space larger Z is closer to the camera.
        float depthDelta = mul((float3x3)frame.view, worldDelta).z;
        if (depthDelta >= sampleOffset.z + BIAS)
            occlusion -= smoothstep(0.0, 1.0, RADIUS / max(abs(depthDelta), 0.000001));
    }

    occlusion /= float(NUM_SAMPLES);
    occlusion = pow(occlusion, MAGNITUDE);
    occlusion = CONTRAST * (occlusion - 0.5) + 0.5;
    occlusion = clamp(occlusion, 0.0, 1.0);

    OutputSSAO[pixelPos] = float4(occlusion, occlusion, occlusion, 1.0);
}
