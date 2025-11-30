// Texture bindings
Texture2D gBufferWorldNormal : register(t0);
Texture2D gBufferSpecular : register(t1);
Texture2D gBufferBaseColor : register(t2);
Texture2D gBufferDepth : register(t3);
Texture2D gBufferPosition : register(t4);
Texture2D ambientOcclusion : register(t5);

// #define USESAMPLERFORSHADOW // To Enable it, enable also in LightingPass.cpp

#if defined(USESAMPLERFORSHADOW)
Texture2D shadowMap : register(t6);
#else
Texture2D<float> shadowMap : register(t6);
#endif

SamplerState texSampler : register(s0);
SamplerComparisonState shadowSampler : register(s1);

// Uniform buffer structs
struct Transforms {
    float4x4 viewProj;
    float4x4 viewProjInv;
    float4x4 viewInv;
};

struct Lights {
    float4 pos;
    float4 dir;
    float4 color;
    float4 ambientColor;
    float4x4 VP;
    float innerConeAngle;
    float outerConeAngle;
};

ConstantBuffer<Transforms> cameraData : register(b0);
ConstantBuffer<Lights> lightData : register(b1);

struct FragmentInput {
    float4 position : SV_Position;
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

float3 generateWorldPositionFromDepth(float2 texturePos, float depth) {
    texturePos.y = 1.0f - texturePos.y;
    float4 ndc = float4((texturePos * 2.0) - 1.0, depth, 1.0);
    float4 worldPosition = mul(cameraData.viewProjInv, ndc);
    worldPosition /= worldPosition.w;
    return worldPosition.xyz;
}

static const float nearDistance = 10.0f;
static const float farDistance = 4000.0f;

float calculateLinearDepth(float depth) {
    return (2.0 * nearDistance) /
           (farDistance + nearDistance - depth * (farDistance - nearDistance));
}

float computeShadow(float4 clipSpaceCoordWrtLight) {
    float3 ndcCoordWrtLight = clipSpaceCoordWrtLight.xyz / clipSpaceCoordWrtLight.w;
    float3 zeroToOneCoordWrtLight = ndcCoordWrtLight;

    // z in vulkan is already in 0 to 1 space
    zeroToOneCoordWrtLight.xy = (zeroToOneCoordWrtLight.xy + 1.0) / 2.0;

    // y needs to be inverted in vulkan
    zeroToOneCoordWrtLight.y = 1.0 - zeroToOneCoordWrtLight.y;

    const float depthBias = 0.00000015;
    zeroToOneCoordWrtLight.z = zeroToOneCoordWrtLight.z - depthBias;

#if defined(USESAMPLERFORSHADOW)
    float depthFromShadowMap = shadowMap.Sample(texSampler, zeroToOneCoordWrtLight.xy).x;
    return step(zeroToOneCoordWrtLight.z, depthFromShadowMap);
#else
    return shadowMap.SampleCmp(shadowSampler, zeroToOneCoordWrtLight.xy, zeroToOneCoordWrtLight.z);
#endif
}

float PCF(float4 clipSpaceCoordWrtLight) {
    // Check if fragment is within light's viewing frustum first
    float3 ndcCoord = clipSpaceCoordWrtLight.xyz / clipSpaceCoordWrtLight.w;
    
    // If outside the light's frustum, no shadow
    if (ndcCoord.x < -1.0 || ndcCoord.x > 1.0 || 
        ndcCoord.y < -1.0 || ndcCoord.y > 1.0 || 
        ndcCoord.z < 0.0 || ndcCoord.z > 1.0 ||
        clipSpaceCoordWrtLight.w <= 0.0) {
        return 1.0; // No shadow - fully lit
    }

    float2 texCoord = ndcCoord.xy;
    texCoord = texCoord * 0.5 + 0.5;
    texCoord.y = 1.0 - texCoord.y;

    uint2 texSize;
    shadowMap.GetDimensions(texSize.x, texSize.y);

    float result = 0.0;
    float2 offset = (1.0 / float2(texSize)) * clipSpaceCoordWrtLight.w;

    for (float i = -1.5; i <= 1.5; i += 1.0) {
        for (float j = -1.5; j <= 1.5; j += 1.0) {
            result += computeShadow(clipSpaceCoordWrtLight +
                                  float4(float2(i, j) * offset, 0.0, 0.0));
        }
    }
    return result / 16.0;
}

[shader("fragment")]
float4 fragmentMain(FragmentInput input) : SV_Target {
    float4 worldPos = gBufferPosition.Sample(texSampler, input.texCoord);

    float3 basecolor = gBufferBaseColor.Sample(texSampler, input.texCoord).rgb;

    if (worldPos.x == 0.0 && worldPos.y == 0.0 && worldPos.z == 0.0 &&
        worldPos.w == 0.0) {
        return float4(basecolor, 1.0);
    }

    float2 gbufferSpecularData = gBufferSpecular.Sample(texSampler, input.texCoord).rg;
    float metallic = gbufferSpecularData.r;
    float roughness = gbufferSpecularData.g;
    float4 gbufferNormalData = gBufferWorldNormal.Sample(texSampler, input.texCoord);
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
    float distanceToLight = length(lightToFragment) * 0.001;
    float attenuation = 1.0 / (distanceToLight * distanceToLight + 0.0001);
    float3 lightDir = normalize(lightToFragment);
    float cosTheta = dot(lightDirection, -lightDir);
    float spotAttenuation = smoothstep(lightData.innerConeAngle, lightData.outerConeAngle, cosTheta);
    float3 lightIntensity = spotAttenuation * attenuation * lightData.color.rgb;

    // Final light contribution
    float3 direct = (NdotL * lightIntensity * (diffuse + specular));

    float ao = ambientOcclusion.Sample(texSampler, input.texCoord).r;

    float4 clipSpaceCoordWrtLight = mul(lightData.VP, float4(worldPos.xyz, 1.0f));
    float vis = PCF(clipSpaceCoordWrtLight);

    if (vis <= 0.001) {
        vis = 0.0;
    }

    float3 finalColor = direct * vis + ambient;

    return float4(finalColor * ao, 1.0);
}