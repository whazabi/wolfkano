import common;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 texCoord : TEXCOORD0;
    nointerpolation uint flatMeshId : TEXCOORD1;
    nointerpolation int flatMaterialId : TEXCOORD2;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float3 modelSpacePos : POSITION0;
    float4 clipSpacePos : POSITION1;
    float4 prevClipSpacePos : POSITION2;
};

[shader("vertex")]
VertexOutput vertexMain(uint baseVertex: SV_StartVertexLocation, uint vertexIndex: SV_VertexID, uint drawIndex: SV_DrawIndex) {
    VertexOutput output;

    uint index = indexAlias[INDICES_INDEX][baseVertex + vertexIndex];
    Vertex vertex = vertexAlias[VERTEX_INDEX][vertexIndex];

    float3 pos = float3(vertex.posX, vertex.posY, vertex.posZ);
    float3 normal = float3(vertex.normalX, vertex.normalY, vertex.normalZ);
    float2 uv = float2(vertex.uvX, vertex.uvY);

    output.position = mul(MVP.projection, mul(MVP.view, mul(float4(pos, 1.0), MVP.model)));

    output.texCoord = uv;
    output.flatMeshId = indirectDrawAlias[INDIRECT_DRAW_INDEX][drawIndex].meshId;
    output.flatMaterialId = vertex.material;
    output.normal = normal;
    output.tangent = float4(vertex.tangentX, vertex.tangentY, vertex.tangentZ, vertex.tangentW);
    output.modelSpacePos = pos;
    output.clipSpacePos = output.position;
    output.prevClipSpacePos = mul(MVP.projection, mul(MVP.prevView, mul(float4(pos, 1.0), MVP.model)));

    return output;
}

// Fragment Shader part starts here

struct FragmentInput {
    float2 texCoord : TEXCOORD0;
    nointerpolation uint flatMeshId : TEXCOORD1;
    nointerpolation int flatMaterialId : TEXCOORD2;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float3 modelSpacePos : POSITION0;
    float4 clipSpacePos : POSITION1;
    float4 prevClipSpacePos : POSITION2;
};

struct FragmentOutput {
    float4 albedo : SV_Target0;
    float4 worldNormal : SV_Target1;
    float4 emissive : SV_Target2;
    float4 specular : SV_Target3;
    float4 position : SV_Target4;
    float2 velocity : SV_Target5;
};

[shader("fragment")]
FragmentOutput fragmentMain(FragmentInput input) {
    FragmentOutput output;

    int albedoIndex = -1;
    int normalIndex = -1;
    int metallicRoughnessIndex = -1;
    int emissiveIndex = -1;
    uint samplerIndex = 0;
    float metallicFactor = 1.0;
    float roughnessFactor = 1.0;

    if (input.flatMaterialId != -1) {
        MaterialData material = materialDataAlias[MATERIAL_DATA_INDEX][input.flatMaterialId];
        albedoIndex = material.albedoIndex;
        normalIndex = material.normalIndex;
        metallicRoughnessIndex = material.metallicRoughnessIndex;
        emissiveIndex = material.emissiveIndex;
        metallicFactor = material.metallicFactor;
        roughnessFactor = material.roughnessFactor;
    }

    if (albedoIndex != -1) {
      output.albedo = BindlessImage2D[albedoIndex].Sample(BindlessSampler[samplerIndex], input.texCoord);
    } else {
      output.albedo = float4(0.5, 0.5, 0.5, 1.0);
    } 

    const float3 n = normalize(input.normal);
    const float3 t = normalize(input.tangent.xyz);
    const float3 b = normalize(cross(n, t) * input.tangent.w);
    const float3x3 tbn = float3x3(t, b, n);

    if (normalIndex != -1) {
        float4 normalSample = BindlessImage2D[normalIndex].Sample(BindlessSampler[samplerIndex], input.texCoord);
        float3 normalTan = normalSample.xyz;
        normalTan.y = 1.0 - normalTan.y;
        normalTan.xy = normalTan.xy * 2.0f - float2(1.0, 1.0);
        normalTan.z = sqrt(max(0.0f, 1.0f - dot(normalTan.xy, normalTan.xy)));

        output.worldNormal.rgb = normalize(mul(tbn, normalize(normalTan)));
    } else {
        output.worldNormal.rgb = n;
    }

    if (metallicRoughnessIndex != -1) {
      float4 mrSample = BindlessImage2D[metallicRoughnessIndex].Sample(BindlessSampler[samplerIndex], input.texCoord);

      float specular = mrSample.b;  // gltf b stores metallic, while g is roughness, ra is not used
      float roughness = mrSample.g;

      output.specular.r = specular * metallicFactor;
      output.specular.g = roughness * roughnessFactor;
    } else {
        output.specular.r = metallicFactor;
        output.specular.g = roughnessFactor;
    }

    output.specular.b = 0.0;
    output.specular.a = 1.0;

    if (emissiveIndex != -1) {
        float4 emSample = BindlessImage2D[emissiveIndex].Sample(BindlessSampler[samplerIndex], input.texCoord);
        output.emissive.rgb = emSample.rgb;
    } else {
        output.emissive.rgb = float3(0.0, 0.0, 0.0);
    }

    output.position = float4(input.modelSpacePos.xyz, 1.0);

    {
      float2 a = (input.clipSpacePos.xy / input.clipSpacePos.w);
      a = (a + 1.0f) / 2.0f;
      a.y = 1.0f - a.y;
      float2 b = (input.prevClipSpacePos.xy / input.prevClipSpacePos.w);
      b = (b + 1.0f) / 2.0f;
      b.y = 1.0f - b.y;
      output.velocity = a - b;
    }

    return output;
}

