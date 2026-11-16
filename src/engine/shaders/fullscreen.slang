static const float2 positions[4] = {
    float2(-1.0, -1.0),
    float2(1.0, -1.0),
    float2(-1.0, 1.0),
    float2(1.0, 1.0)
};

static const float2 texCoords[4] = {
    float2(0.0, 1.0),
    float2(1.0, 1.0),
    float2(0.0, 0.0),
    float2(1.0, 0.0)
};

struct VertexOutput {
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
};

layout(set = 0, binding = 0) Sampler2D fragSampler;
struct FullScreenPushConst {
  bool showAsDepth;
};

layout(push_constant) ConstantBuffer<FullScreenPushConst> pushConst;

static const float nearDistance = 10.0f;
static const float farDistance = 4000.0f;

float calculateLinearDepth(float depth) {
  return (2.0 * nearDistance) / (farDistance + nearDistance - depth * (farDistance - nearDistance));
}

[shader("vertex")]
// Vulkan's index avoids the BaseVertex/DrawParameters requirement introduced
// by HLSL SV_VertexID. Fullscreen draws always start at vertex zero.
VertexOutput vertexMain(uint vertexIndex : SV_VulkanVertexID) {
    VertexOutput output;
    output.position = float4(positions[vertexIndex], 0.0, 1.0);
    output.texCoord = texCoords[vertexIndex];
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target {
  float4 color = fragSampler.Sample(input.texCoord);
  if (pushConst.showAsDepth != 0) {
    color = float4(float3(calculateLinearDepth(color.r)), 1.0);
  }
  return color;
}
