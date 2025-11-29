// ============================================================================
// Core Interfaces - The Power of Slang
// ============================================================================

interface IMaterial {
    float3 evaluateDiffuse(float3 L, float3 V, float3 N, float3 baseColor, float2 uv);
    float3 evaluateSpecular(float3 L, float3 V, float3 N, float3 F0, float roughness, float2 uv);
    float3 getBaseColor(float2 uv);
    float2 getMetallicRoughness(float2 uv);
    float3 getNormal(float2 uv, float3 worldNormal);
}

interface ILight {
    float3 getDirection(float3 worldPos);
    float3 getIntensity(float3 worldPos, float3 lightDir);
    float4 getLightSpaceCoord(float3 worldPos);
    bool isInRange(float3 worldPos);
}

interface IShadowSampler {
    float computeShadow(float4 lightSpaceCoord);
    float computePCF(float4 lightSpaceCoord);
}

interface IBRDF {
    float3 evaluateDiffuse(float3 L, float3 V, float3 N, float3 albedo);
    float3 evaluateSpecular(float3 L, float3 V, float3 N, float3 F0, float roughness);
}

// ============================================================================
// BRDF Implementations
// ============================================================================

struct LambertianBRDF : IBRDF {
    float3 evaluateDiffuse(float3 L, float3 V, float3 N, float3 albedo) {
        return albedo / 3.14159265359;
    }
    
    float3 evaluateSpecular(float3 L, float3 V, float3 N, float3 F0, float roughness) {
        return float3(0, 0, 0); // No specular for pure Lambertian
    }
}

struct CookTorranceBRDF : IBRDF {
    float3 evaluateDiffuse(float3 L, float3 V, float3 N, float3 albedo) {
        return albedo / 3.14159265359;
    }
    
    float3 evaluateSpecular(float3 L, float3 V, float3 N, float3 F0, float roughness) {
        float3 H = normalize(V + L);
        float NdotH = max(dot(N, H), 0.0);
        float NdotV = max(dot(N, V), 0.0);
        float NdotL = max(dot(N, L), 0.0);
        float VdotH = max(dot(H, V), 0.0);
        
        float3 F = fresnelSchlick(VdotH, F0);
        float D = distributionGGX(NdotH, roughness);
        float G = geometrySmith(NdotV, NdotL, roughness);
        
        return D * G * F / (4.0 * NdotV * NdotL + 0.0001);
    }
}

// ============================================================================
// Material Implementations
// ============================================================================

struct PBRMaterial : IMaterial {
    Texture2D baseColorTexture;
    Texture2D metallicRoughnessTexture;
    Texture2D normalTexture;
    SamplerState sampler;
    
    float3 baseColorFactor;
    float metallicFactor;
    float roughnessFactor;
    
    float3 evaluateDiffuse(float3 L, float3 V, float3 N, float3 baseColor, float2 uv) {
        return baseColor / 3.14159265359;
    }
    
    float3 evaluateSpecular(float3 L, float3 V, float3 N, float3 F0, float roughness, float2 uv) {
        // Cook-Torrance implementation
        float3 H = normalize(V + L);
        float NdotH = max(dot(N, H), 0.0);
        float NdotV = max(dot(N, V), 0.0);
        float NdotL = max(dot(N, L), 0.0);
        float VdotH = max(dot(H, V), 0.0);
        
        float3 F = fresnelSchlick(VdotH, F0);
        float D = distributionGGX(NdotH, roughness);
        float G = geometrySmith(NdotV, NdotL, roughness);
        
        return D * G * F / (4.0 * NdotV * NdotL + 0.0001);
    }
    
    float3 getBaseColor(float2 uv) {
        return baseColorTexture.Sample(sampler, uv).rgb * baseColorFactor;
    }
    
    float2 getMetallicRoughness(float2 uv) {
        float2 mr = metallicRoughnessTexture.Sample(sampler, uv).bg; // Blue = metallic, Green = roughness
        return float2(mr.x * metallicFactor, mr.y * roughnessFactor);
    }
    
    float3 getNormal(float2 uv, float3 worldNormal) {
        float3 normalSample = normalTexture.Sample(sampler, uv).xyz * 2.0 - 1.0;
        // Simplified normal mapping - in practice you'd do proper TBN transformation
        return normalize(worldNormal + normalSample * 0.1);
    }
}

struct SimpleMaterial : IMaterial {
    float3 baseColor;
    float metallic;
    float roughness;
    
    float3 evaluateDiffuse(float3 L, float3 V, float3 N, float3 baseColor, float2 uv) {
        return baseColor / 3.14159265359;
    }
    
    float3 evaluateSpecular(float3 L, float3 V, float3 N, float3 F0, float roughness, float2 uv) {
        CookTorranceBRDF brdf;
        return brdf.evaluateSpecular(L, V, N, F0, roughness);
    }
    
    float3 getBaseColor(float2 uv) { return baseColor; }
    float2 getMetallicRoughness(float2 uv) { return float2(metallic, roughness); }
    float3 getNormal(float2 uv, float3 worldNormal) { return worldNormal; }
}

// ============================================================================
// Light Implementations
// ============================================================================

struct SpotLight : ILight {
    float4 position;
    float4 direction;
    float4 color;
    float4x4 viewProjMatrix;
    float innerConeAngle;
    float outerConeAngle;
    float range;
    
    float3 getDirection(float3 worldPos) {
        return normalize(position.xyz - worldPos);
    }
    
    float3 getIntensity(float3 worldPos, float3 lightDir) {
        float3 lightToFragment = position.xyz - worldPos;
        float3 lightDirection = normalize(-direction.xyz);
        float distanceToLight = length(lightToFragment) * 0.001;
        float attenuation = 1.0 / (distanceToLight * distanceToLight + 0.0001);
        
        float cosTheta = dot(lightDirection, -lightDir);
        float spotAttenuation = smoothstep(cos(outerConeAngle), cos(innerConeAngle), cosTheta);
        
        return spotAttenuation * attenuation * color.rgb;
    }
    
    float4 getLightSpaceCoord(float3 worldPos) {
        return mul(viewProjMatrix, float4(worldPos, 1.0));
    }
    
    bool isInRange(float3 worldPos) {
        float dist = distance(position.xyz, worldPos);
        return dist < range;
    }
}

struct DirectionalLight : ILight {
    float4 direction;
    float4 color;
    float4x4 viewProjMatrix;
    
    float3 getDirection(float3 worldPos) {
        return normalize(-direction.xyz);
    }
    
    float3 getIntensity(float3 worldPos, float3 lightDir) {
        return color.rgb; // No attenuation for directional lights
    }
    
    float4 getLightSpaceCoord(float3 worldPos) {
        return mul(viewProjMatrix, float4(worldPos, 1.0));
    }
    
    bool isInRange(float3 worldPos) {
        return true; // Directional lights affect everything
    }
}

// ============================================================================
// Shadow Sampler Implementations
// ============================================================================

struct PCFShadowSampler : IShadowSampler {
    Texture2D shadowMap;
    SamplerComparisonState shadowSampler;
    
    float computeShadow(float4 lightSpaceCoord) {
        float3 ndcCoord = lightSpaceCoord.xyz / lightSpaceCoord.w;
        float3 shadowCoord = ndcCoord;
        shadowCoord.xy = (shadowCoord.xy + 1.0) / 2.0;
        shadowCoord.y = 1.0 - shadowCoord.y;
        
        const float depthBias = 0.00000005;
        shadowCoord.z = shadowCoord.z - depthBias;
        
        return shadowMap.SampleCmp(shadowSampler, shadowCoord.xy, shadowCoord.z);
    }
    
    float computePCF(float4 lightSpaceCoord) {
        float3 ndcCoord = lightSpaceCoord.xyz / lightSpaceCoord.w;
        
        if (ndcCoord.x < -1.0 || ndcCoord.x > 1.0 || 
            ndcCoord.y < -1.0 || ndcCoord.y > 1.0 || 
            ndcCoord.z < 0.0 || ndcCoord.z > 1.0 ||
            lightSpaceCoord.w <= 0.0) {
            return 1.0;
        }
        
        float2 texCoord = ndcCoord.xy * 0.5 + 0.5;
        texCoord.y = 1.0 - texCoord.y;
        
        int2 texSize;
        shadowMap.GetDimensions(texSize.x, texSize.y);
        float2 offset = (1.0 / float2(texSize)) * lightSpaceCoord.w;
        
        float result = 0.0;
        [unroll]
        for (float i = -1.5; i <= 1.5; i += 1.0) {
            [unroll]
            for (float j = -1.5; j <= 1.5; j += 1.0) {
                result += computeShadow(lightSpaceCoord + float4(float2(i, j) * offset, 0.0, 0.0));
            }
        }
        return result / 16.0;
    }
}

struct NoShadowSampler : IShadowSampler {
    float computeShadow(float4 lightSpaceCoord) { return 1.0; }
    float computePCF(float4 lightSpaceCoord) { return 1.0; }
}

// ============================================================================
// Generic Lighting Function - The Magic Happens Here!
// ============================================================================

template<typename TMaterial : IMaterial, typename TLight : ILight, typename TShadow : IShadowSampler>
float3 evaluateLighting(TMaterial material, TLight light, TShadow shadowSampler, 
                       float3 worldPos, float3 worldNormal, float3 camPos, float2 uv) {
    
    // Early exit if light doesn't affect this fragment
    if (!light.isInRange(worldPos)) {
        return float3(0, 0, 0);
    }
    
    // Get material properties
    float3 baseColor = material.getBaseColor(uv);
    float2 metallicRoughness = material.getMetallicRoughness(uv);
    float metallic = metallicRoughness.x;
    float roughness = metallicRoughness.y;
    float3 N = material.getNormal(uv, worldNormal);
    
    // Lighting vectors
    float3 L = light.getDirection(worldPos);
    float3 V = normalize(camPos - worldPos);
    float NdotL = max(dot(N, L), 0.0);
    
    if (NdotL <= 0.0) return float3(0, 0, 0);
    
    // BRDF evaluation
    float3 F0 = lerp(float3(0.04, 0.04, 0.04), baseColor, metallic);
    float3 diffuse = material.evaluateDiffuse(L, V, N, baseColor, uv);
    float3 specular = material.evaluateSpecular(L, V, N, F0, roughness, uv);
    
    // Fresnel for energy conservation
    float3 H = normalize(V + L);
    float VdotH = max(dot(H, V), 0.0);
    float3 F = fresnelSchlick(VdotH, F0);
    float3 kD = (1.0 - F) * (1.0 - metallic);
    
    // Light intensity and shadows
    float3 lightIntensity = light.getIntensity(worldPos, L);
    float4 lightSpaceCoord = light.getLightSpaceCoord(worldPos);
    float shadowFactor = shadowSampler.computePCF(lightSpaceCoord);
    
    return NdotL * lightIntensity * shadowFactor * (kD * diffuse + specular);
}

// ============================================================================
// Parameter Blocks
// ============================================================================

struct CameraData {
    float4x4 viewProj;
    float4x4 viewProjInv;
    float4x4 viewInv;
}

struct EnvironmentData {
    float4 ambientColor;
    float ambientIntensity;
}

// G-Buffer textures
Texture2D gBufferWorldNormal;
Texture2D gBufferSpecular;
Texture2D gBufferBaseColor;
Texture2D gBufferPosition;
Texture2D ambientOcclusion;
SamplerState defaultSampler;

ParameterBlock<CameraData> camera;
ParameterBlock<EnvironmentData> environment;

// ============================================================================
// Configurable Shader Variants
// ============================================================================

struct ShaderConfig {
    static const bool USE_PBR_MATERIALS = true;
    static const bool USE_PCF_SHADOWS = true;
    static const bool USE_SPOT_LIGHTS = true;
}

// ============================================================================
// Main Fragment Shader - Now Completely Generic!
// ============================================================================

struct VertexOutput {
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target {
    // Sample G-Buffer
    float3 worldPos = gBufferPosition.Sample(defaultSampler, input.texCoord).xyz;
    float3 basecolor = gBufferBaseColor.Sample(defaultSampler, input.texCoord).rgb;
    
    // Early exit for background
    if (all(worldPos == 0.0)) {
        return float4(basecolor, 1.0);
    }
    
    float3 worldNormal = normalize(gBufferWorldNormal.Sample(defaultSampler, input.texCoord).xyz);
    float3 camPos = camera.viewInv[3].xyz;
    float ao = ambientOcclusion.Sample(defaultSampler, input.texCoord).r;
    
    // Create material instance based on config
    let material = createMaterial<ShaderConfig.USE_PBR_MATERIALS>(input.texCoord);
    
    // Create light instance based on config  
    let light = createLight<ShaderConfig.USE_SPOT_LIGHTS>();
    
    // Create shadow sampler based on config
    let shadowSampler = createShadowSampler<ShaderConfig.USE_PCF_SHADOWS>();
    
    // Evaluate lighting - completely generic!
    float3 directLighting = evaluateLighting(material, light, shadowSampler, 
                                           worldPos, worldNormal, camPos, input.texCoord);
    
    // Ambient lighting
    float3 ambient = environment.ambientColor.rgb * material.getBaseColor(input.texCoord) * environment.ambientIntensity;
    
    // Final color
    float3 finalColor = (directLighting + ambient) * ao;
    
    return float4(finalColor, 1.0);
}

// ============================================================================
// Factory Functions for Different Configurations
// ============================================================================

template<bool usePBR>
auto createMaterial(float2 uv) {
    if constexpr (usePBR) {
        PBRMaterial mat;
        // Initialize PBR material from G-buffer or textures
        return mat;
    } else {
        SimpleMaterial mat;
        mat.baseColor = gBufferBaseColor.Sample(defaultSampler, uv).rgb;
        float2 specData = gBufferSpecular.Sample(defaultSampler, uv).rg;
        mat.metallic = specData.r;
        mat.roughness = specData.g;
        return mat;
    }
}

template<bool useSpotLight>
auto createLight() {
    if constexpr (useSpotLight) {
        SpotLight light;
        // Initialize from uniform buffer or parameter block
        return light;
    } else {
        DirectionalLight light;
        // Initialize directional light
        return light;
    }
}

template<bool usePCF>
auto createShadowSampler() {
    if constexpr (usePCF) {
        PCFShadowSampler sampler;
        // Initialize with shadow map
        return sampler;
    } else {
        NoShadowSampler sampler;
        return sampler;
    }
}

// BRDF helper functions (same as your original)
float3 fresnelSchlick(float cosTheta, float3 F0) {
    return F0 + (1.0 - F0) * pow(1.0 - cosTheta, 5.0);
}

float distributionGGX(float NdotH, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH2 = NdotH * NdotH;
    
    float num = a2;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = 3.14159265359 * denom * denom;
    
    return num / denom;
}

float geometrySchlickGGX(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;
    
    float num = NdotV;
    float denom = NdotV * (1.0 - k) + k;
    
    return num / denom;
}

float geometrySmith(float NdotV, float NdotL, float roughness) {
    float ggx2 = geometrySchlickGGX(NdotV, roughness);
    float ggx1 = geometrySchlickGGX(NdotL, roughness);
    
    return ggx1 * ggx2;
}
