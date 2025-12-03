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
VertexOutput main(uint baseVertex: SV_StartVertexLocation, uint vertexIndex: SV_VertexID, uint drawIndex: SV_DrawIndex) {
    VertexOutput output;

    uint index = indexAlias[INDICES_INDEX].indices[baseVertex + vertexIndex];
    Vertex vertex = vertexAlias[VERTEX_INDEX].vertices[vertexIndex];

    float3 pos = float3(vertex.posX, vertex.posY, vertex.posZ);
    float3 normal = float3(vertex.normalX, vertex.normalY, vertex.normalZ);
    float2 uv = float2(vertex.uvX, vertex.uvY);

    output.position = mul(MVP.projection, mul(MVP.view, mul(float4(pos, 1.0), MVP.model)));

    output.texCoord = uv;
    output.flatMeshId = indirectDrawAlias[INDIRECT_DRAW_INDEX].meshDraws[drawIndex].meshId;
    output.flatMaterialId = vertex.material;
    output.normal = normal;
    output.tangent = float4(vertex.tangentX, vertex.tangentY, vertex.tangentZ, vertex.tangentW);
    output.modelSpacePos = pos;
    output.clipSpacePos = output.position;
    output.prevClipSpacePos = mul(MVP.projection, mul(MVP.prevView, mul(float4(pos, 1.0), MVP.model)));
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
    float4 emissive : SV_TARGET2;
    float4 specular : SV_TARGET3;
    float4 position : SV_TARGET4;
    float4 velocity : SV_TARGET5; 
};

[shader("fragment")]
FragmentOutput main(FragmentInput input) {
    FragmentOutput output;

    int albedoIndex = -1;
    int normalIndex = -1;
    int metallicRoughnessIndex = -1;
    int emissiveIndex = -1;
    uint samplerIndex = 0;
    float metallicFactor = 1.0;
    float roughnessFactor = 1.0;

    if (input.flatMaterialId != -1) {
        MaterialData material = materialDataAlias[MATERIAL_DATA_INDEX].materials[input.flatMaterialId];
        albedoIndex = material.albedoIndex;
        normalIndex = material.normalIndex;
        metallicRoughnessIndex = material.metallicRoughnessIndex;
        emissiveIndex = material.emissiveIndex;
        metallicFactor = material.metallicFactor;
        roughnessFactor = material.roughnessFactor;
    }

    if (albedoIndex != -1) {
      output.albedo = BindlessImage2D[albedoIndex].Sample(BindlessSampler[samplerIndex], input.texCoord);
    }
}

