import common;




layout (set = 0, binding = 0) ConstantBuffer<Transforms> mvp;

[shader("vertex")]
float4 main(uint vertexID: SV_VertexID) : SV_POSITION {
  Vertex vertex = vertexAlias[VERTEX_INDEX].vertices[vertexID];
  float3 pos = float3(vertex.posX, vertex.posY, vertex.posZ);
  return mul(mvp.projection, mul(mvp.view, mul(float4(pos, 1.0), mvp.model)));
}
