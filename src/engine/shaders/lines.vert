#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec3 color;
layout(push_constant) uniform Constants {mat4 vp;vec4 camera;float selected;int objectId;int instanceId;float padding;} constants;
layout(location=0) out vec3 rgb;
void main(){gl_Position=constants.vp*vec4(position,1);rgb=color;}
