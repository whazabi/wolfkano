// Texture bindings
layout(set = 0, binding = 0) Sampler2D gBufferWorldNormal;
layout(set = 0, binding = 1) Sampler2D gBufferSpecular;
layout(set = 0, binding = 2) Sampler2D gBufferBaseColor;
layout(set = 0, binding = 3) Sampler2D<float> gBufferDepth;
layout(set = 0, binding = 4) Sampler2D gBufferPosition;
layout(set = 0, binding = 5) Sampler2D ambientOcclusion;

layout(set = 0, binding = 6) Sampler2DShadow shadowMap;
layout(set = 0, binding = 7) Sampler2D emissive;

#define FRAME_BINDING 8
#include "frame.slang"
#define cameraData frame.lightingCamera
#define lightData frame.light

struct FragmentInput {
  float2 texCoord : TEXCOORD0;
};

// BRDF Functions
// Calculates Fresnel-Schlick approximation.
// Determines how much light is reflected vs refracted based on the view angle.
float3 fresnelSchlick(float cosTheta, float3 F0) {
  return F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);
}

// GGX/Trowbridge-Reitz
// Determines the distribution of microfacets on the surface.
// It models how rough or smooth a surface appears.
float distributionGGX(float NdotH, float roughness) {
  float a = roughness * roughness;
  float a2 = a * a;
  float NdotH2 = NdotH * NdotH;

  float nom = a2;
  float denom = (NdotH2 * (a2 - 1.0) + 1.0);
  denom = 3.14159265359 * denom * denom;

  return nom / denom;
}

// Calculates geometric attenuation.
// It represents the probability that light isn't blocked by microfacets.
float geometrySchlickGGX(float NdotV, float roughness) {
  float r = (roughness + 1.0) * 0.5;
  float r2 = r * r;

  return NdotV / (NdotV * (1.0 - r2) + r2);
}

float geometrySmith(float NdotV, float NdotL, float roughness) {
  float ggx2 = geometrySchlickGGX(NdotV, roughness);
  float ggx1 = geometrySchlickGGX(NdotL, roughness);

  return ggx1 * ggx2;
}

float2 receiverDepthGradient(float3 ndc, float3 geometricNormal) {
  float3 axis = abs(geometricNormal.z) < 0.9 ? float3(0, 0, 1) : float3(0, 1, 0);
  float3 tangent = normalize(cross(axis, geometricNormal));
  float3 bitangent = cross(geometricNormal, tangent);
  float4 t = mul(frame.shadowVp, float4(tangent, 0.0));
  float4 b = mul(frame.shadowVp, float4(bitangent, 0.0));
  // These quotient derivatives share a factor of 1/w, which cancels when
  // solving for the change in receiver depth per unit of shadow UV.
  float3 dt = t.xyz - ndc * t.w;
  float3 db = b.xyz - ndc * b.w;
  float determinant = dt.x * db.y - dt.y * db.x;
  if (abs(determinant) <= 1e-5 * length(dt.xy) * length(db.xy)) return float2(0.0);
  return float2(2.0, -2.0) *
         float2(dt.z * db.y - dt.y * db.z, dt.x * db.z - dt.z * db.x) / determinant;
}

float4 pcfWeights(float coordinate, float firstTexel) {
  float4 delta = firstTexel + float4(0, 1, 2, 3) - coordinate;
  // Combine the bilinear weights of the four original sample offsets.
  return 0.25 * (saturate(1.0 - abs(delta + 0.75)) + saturate(1.0 - abs(delta + 0.25)) +
                 saturate(1.0 - abs(delta - 0.25)) + saturate(1.0 - abs(delta - 0.75)));
}

float PCF(float4 clip, float3 geometricNormal) {
  if (clip.w <= 0.0) return 1.0;
  float3 ndc = clip.xyz / clip.w;
  if (any(abs(ndc.xy) > 1.0) || ndc.z < 0.0 || ndc.z > 1.0) return 1.0;

  float2 uv = ndc.xy * float2(0.5, -0.5) + 0.5;
  float2 texSize;
  shadowMap.GetDimensions(texSize.x, texSize.y);
  float2 texel = uv * texSize - 0.5;
  float2 first = floor(texel - 0.75);
  float4 weightsX = pcfWeights(texel.x, first.x);
  float4 weightsY = pcfWeights(texel.y, first.y);
  float2 gradient = receiverDepthGradient(ndc, geometricNormal);

  float result = 0.0;
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      float2 tap = (clamp(first + float2(x, y), 0.0, texSize - 1.0) + 0.5) / texSize;
      // Evaluate the receiver plane at the exact depth texel being compared.
      // The remaining bias covers depth rounding rather than surface slope.
      float receiverDepth = saturate(ndc.z + dot(gradient, tap - uv)) + 2.4e-7;
      result += weightsX[x] * weightsY[y] * shadowMap.SampleCmpLevelZero(tap, receiverDepth);
    }
  }
  return result;
}

float4 shade(FragmentInput input, float4 worldPos) {
  float3 basecolor = gBufferBaseColor.Sample(input.texCoord).rgb;

  if (worldPos.x == 0.0 && worldPos.y == 0.0 && worldPos.z == 0.0 && worldPos.w == 0.0) {
    return float4(basecolor, 1.0);
  }

  float ao = ambientOcclusion.Sample(input.texCoord).r;
  float3 emissiveColor = emissive.Sample(input.texCoord).rgb;
  if (all(lightData.color.rgb == 0.0)) {
    // An explicitly disabled light must not evaluate a degenerate unlit BRDF
    // (e.g. zero roughness), or NaNs could erase otherwise valid emission.
    return float4((lightData.ambientColor.rgb * basecolor + emissiveColor) * ao, 1.0);
  }

  float4 specularData = gBufferSpecular.Sample(input.texCoord);
  float metallic = specularData.r;
  float roughness = specularData.g;
  float4 gbufferNormalData = gBufferWorldNormal.Sample(input.texCoord);
  float3 N = normalize(gbufferNormalData.xyz);

  float3 camPos = cameraData.viewInv[3].xyz;
  float3 V = normalize(camPos - worldPos.xyz);

  float3 F0 = float3(0.04, 0.04, 0.04);
  F0 = lerp(F0, basecolor, metallic);
  float3 L = normalize(lightData.pos.xyz - worldPos.xyz);
  float NdotL = max(dot(N, L), 0.0);

  float3 H = normalize(V + L);
  float NdotH = max(dot(N, H), 0.0);
  float NdotV = max(dot(N, V), 0.0);
  float VdotH = max(dot(H, V), 0.0);

  float3 F = fresnelSchlick(VdotH, F0);
  float D = distributionGGX(NdotH, roughness);
  float G = geometrySmith(NdotV, NdotL, roughness);

  float3 specular = D * G * F / (4.0 * NdotV * NdotL + 0.0001);

  float3 kD = float3(1.0, 1.0, 1.0) - F;

  float3 diffuse = kD * basecolor / 3.14159265359;

  float3 ambient = lightData.ambientColor.rgb * basecolor;

  // Spotlight calculations
  float3 lightToFragment = lightData.pos.xyz - worldPos.xyz;
  float3 lightDirection = normalize(-lightData.dir.xyz);
  float distanceToLight = length(lightToFragment) * frame.settings.w;
  float attenuation = 1.0 / (distanceToLight * distanceToLight + 0.0001);
  float3 lightDir = normalize(lightToFragment);
  float cosTheta = dot(lightDirection, -lightDir);
  float spotAttenuation =
      smoothstep(lightData.innerConeAngle, lightData.outerConeAngle, cosTheta);
  float3 lightIntensity = spotAttenuation * attenuation * lightData.color.rgb;

  // Final light contribution
  float3 direct = (NdotL * lightIntensity * (diffuse + specular));

  float vis = 1.0;
  if (frame.settings.y != 0.0) {
    float4 lightClip = mul(frame.shadowVp, float4(worldPos.xyz, 1.0));
    float3 geometricNormal = float3(specularData.ba, gbufferNormalData.a);
    vis = PCF(lightClip, geometricNormal);
  }

  if (vis <= 0.001) {
    vis = 0.0;
  }
  float3 finalColor = direct * vis + ambient + emissiveColor;

  return float4(finalColor * ao, 1.0);
}

struct FragmentOutput {
  float4 color : SV_Target;
  float depth : SV_Depth;
};

[shader("fragment")]
FragmentOutput fragmentMain(FragmentInput input, float4 position : SV_Position) {
  float4 worldPos = gBufferPosition.Sample(input.texCoord);
  FragmentOutput output;
  output.color = shade(input, worldPos);
  output.depth = frame.settings.z;
  if (worldPos.w != 0.0) {
    float depth = gBufferDepth.Load(int3(int2(position.xy), 0));
    // Only the OpenUSD compositor requests forward depth. Native outputs
    // keep the camera depth values and their full floating-point precision.
    output.depth = frame.settings.x != 0.0 ? 1.0 - depth : depth;
  }
  return output;
}
