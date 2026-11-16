#include "common.slang"
[shader("vertex")]
float4 vertexMain(VertexInput vertex) : SV_Position {
    return mul(draw.vp, worldPosition(vertex.position));
}
// The reference shadow pass deliberately has no opacity test.
[shader("fragment")]
void fragmentMain() {}
