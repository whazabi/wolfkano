#version 460
#extension GL_EXT_buffer_reference2 : require

layout(set = 0, binding = 0) uniform Transforms {
    mat4 model;
    mat4 view;
    mat4 projection;
    mat4 prevView;
    mat4 jitterMat;
}
MVP;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inTangent;
layout(location = 3) in vec3 inTexCoord;
layout(location = 4) in vec3 inMaterial;

layout(location = 0) out vec2 outTexCoord;
layout(location = 1) out vec2 outNormal;
layout(location = 2) out vec2 outTangent;

void main() {
    gl_Position = MVP.projection * MVP.view * MVP.model * vec4(inPosition, 1.0);
    outTexCoord = inTexCoord.xy;
    outNormal = inNormal.xy;
    outTangent = inTangent.xy;
}