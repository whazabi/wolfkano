#include "common.slang"

// Inputs provided by the Input Assembler
struct VSInput
{
    // Maps to gl_VertexIndex (Index from buffer + Vertex Offset)
    uint vertexId : SV_VertexID;
    
    // Maps to gl_DrawID (For indirect draws)
    uint drawId : SV_DrawIndex; 
};

// Outputs to the Fragment Shader
struct VSOutput
{
  float4 position : SV_Position;

  [[vk::location(0)]] float2 texCoord : TEXCOORD0;
  [[vk::location(1)]] nointerpolation uint meshId : MESH_ID;
  [[vk::location(2)]] nointerpolation int materialId : MATERIAL_ID;
  [[vk::location(3)]] float3 normal : NORMAL;
  [[vk::location(4)]] float4 tangent : TANGENT;
  [[vk::location(5)]] float3 modelPos : POSITION1;
  [[vk::location(6)]] float4 clipPos : POSITION2;
  [[vk::location(7)]] float4 prevClipPos : POSITION3;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input)
{
  // 1. Load Vertex Data (Position, Normal, UV, etc.)
  Vertex vertex = LoadVertexFromBuffer(input.vertexId);

  // 2. Load Indirect Data (Mesh ID) using the Draw ID
  IndirectDrawDataAndMeshData indirectData = LoadIndirectData(input.drawId);

  // 3. Unpack Vertex Properties
  float3 pos = float3(vertex.posX, vertex.posY, vertex.posZ);
  float3 normal = float3(vertex.normalX, vertex.normalY, vertex.normalZ);
  float2 uv = float2(vertex.uvX, vertex.uvY);
  float4 tangent = float4(vertex.tangentX, vertex.tangentY, vertex.tangentZ, vertex.tangentW);

  float4 worldPos = float4(pos, 1.0);

  // 4. Matrix Multiplication (Column-Vector style: P * V * M * v)
  float4 modelPos = mul(worldPos, MVP.model);
  float4 viewPos = mul(modelPos, MVP.view);
  float4 clipPos = mul(viewPos, MVP.projection);

  // Calculate Previous Clip Position for TAA/Motion Vectors
  float4 prevClipPos = mul(MVP.projection, mul(MVP.prevView, mul(worldPos, MVP.model)));

  // 5. Fill Output Structure
  VSOutput output;
  output.position = clipPos;

  output.texCoord = uv;
  output.meshId = indirectData.meshId;
  output.materialId = vertex.material;
  output.normal = normal;
  output.tangent = tangent;
  output.modelPos = pos;
  output.clipPos = clipPos;
  output.prevClipPos = prevClipPos;

  // Optional: printf debugging (Requires 'debug-printf' capability enabled in C++)
  // printf("Vtx: %u | Draw: %u | Mesh: %u | Mat: %d\n", input.vertexId, input.drawId, indirectData.meshId, vertex.material);

  return output;
}

// Fragment Shader part starts here

struct FragmentInput {
  [[vk::location(0)]] float2 texCoord : TEXCOORD0;
  [[vk::location(1)]] nointerpolation uint meshId : MESH_ID;
  [[vk::location(2)]] nointerpolation int materialId : MATERIAL_ID;
  [[vk::location(3)]] float3 normal : NORMAL;
  [[vk::location(4)]] float4 tangent : TANGENT;
  [[vk::location(5)]] float3 modelPos : POSITION1;
  [[vk::location(6)]] float4 clipPos : POSITION2;
  [[vk::location(7)]] float4 prevClipPos : POSITION3;
};

struct FragmentOutput {
  [[vk::location(0)]] float4 baseColor : SV_Target0;
  [[vk::location(1)]] float4 worldNormal : SV_Target1;
  [[vk::location(2)]] float4 emissive : SV_Target2;
  [[vk::location(3)]] float4 specular : SV_Target3;
  [[vk::location(4)]] float4 position : SV_Target4;
  [[vk::location(5)]] float2 velocity : SV_Target5;
};

[shader("fragment")]
FragmentOutput fragmentMain(FragmentInput input)
{
  // --- 1. Material Setup ---
  int basecolorIndex = -1;
  int normalIndex = -1;
  int metallicRoughnessIndex = -1;
  int emissiveIndex = -1;

  // Default sampler (usually index 0 in bindless array)
  uint samplerIndex = 0;
  SamplerState defaultSampler = BindlessSampler[samplerIndex];

  float metallicFactor = 1.0;
  float roughnessFactor = 1.0;

  // Load Material Data
  if (input.materialId != -1)
    {
    MaterialData mat = LoadMaterialData(input.materialId);

    basecolorIndex = mat.basecolorIndex;
    normalIndex = mat.normalIndex;
    metallicRoughnessIndex = mat.metallicRoughnessIndex;
    emissiveIndex = mat.emissiveIndex;
    metallicFactor = mat.metallicFactor;
    roughnessFactor = mat.roughnessFactor;
  }

  FragmentOutput output;

  // --- 2. Base Color ---
  if (basecolorIndex != -1)
    {
    Texture2D tex = BindlessImage2D[basecolorIndex];
    output.baseColor = tex.Sample(defaultSampler, input.texCoord);
  }
    else
    {
    output.baseColor = float4(0.5, 0.5, 0.5, 1.0);
  }

  // --- 3. Normal Mapping ---
  float3 n = normalize(input.normal);
  float3 t = normalize(input.tangent.xyz);
  // Reconstruct Bitangent (Bi-normal)
  float3 b = normalize(cross(n, t) * input.tangent.w);

  if (normalIndex != -1)
    {
    Texture2D tex = BindlessImage2D[normalIndex];
    float4 normalTexSampled = tex.Sample(defaultSampler, input.texCoord);

    float3 normalTan = normalTexSampled.xyz;

    // Flip Y (DirectX vs OpenGL normal map convention fix)
    normalTan.y = 1.0f - normalTan.y;

    // Expand [0,1] to [-1,1]
    normalTan.xy = normalTan.xy * 2.0f - float2(1.0f);

    // Reconstruct Z
    normalTan.z = sqrt(max(0.0f, 1.0f - dot(normalTan.xy, normalTan.xy)));

    // Transform Tangent Space -> World Space (Manual matrix multiply)
    // Equivalent to: tbn * normalTan
    output.worldNormal.rgb = normalize(t * normalTan.x + b * normalTan.y + n * normalTan.z);
    output.worldNormal.a = 1.0;  // Fill alpha
  }
    else
    {
    output.worldNormal = float4(n, 1.0);
  }

  // --- 4. Metallic / Roughness ---
  if (metallicRoughnessIndex != -1)
    {
    Texture2D tex = BindlessImage2D[metallicRoughnessIndex];
    float4 mrSample = tex.Sample(defaultSampler, input.texCoord);

    // GLTF Standard: Blue = Metallic, Green = Roughness
    float specular = mrSample.b;
    float roughness = mrSample.g;

    output.specular.r = specular * metallicFactor;
    output.specular.g = roughness * roughnessFactor;
  }
    else
    {
    output.specular.r = metallicFactor;
    output.specular.g = roughnessFactor;
  }

  output.specular.b = 0.0;
  output.specular.a = 1.0;

  // --- 5. Emissive ---
  if (emissiveIndex != -1)
    {
    Texture2D tex = BindlessImage2D[emissiveIndex];
    float4 emissiveSample = tex.Sample(defaultSampler, input.texCoord);
    output.emissive = float4(emissiveSample.rgb, 1.0);
  }
    else
    {
    output.emissive = float4(0.0, 0.0, 0.0, 1.0);
  }

  // --- 6. Position ---
  output.position = float4(input.modelPos, 1.0);

  // --- 7. Velocity (Motion Vectors) ---
  {
    float2 a = (input.clipPos.xy / input.clipPos.w);
    a = (a + 1.0f) / 2.0f;
    a.y = 1.0 - a.y;  // Flip Y for screen space UVs

    float2 b = (input.prevClipPos.xy / input.prevClipPos.w);
    b = (b + 1.0f) / 2.0f;
    b.y = 1.0 - b.y;  // Flip Y for screen space UVs

    output.velocity = (a - b);
  }

  return output;
}
