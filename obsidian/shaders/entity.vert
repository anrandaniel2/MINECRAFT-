#version 450
layout(set = 0, binding = 0) uniform Camera {
    mat4 viewProj;
    mat4 invViewProj;
    vec4 cameraPos;
    vec4 sunDir;
    vec4 fogColor;
    vec4 fogParams;
    vec4 skyZenith;
    vec4 skyHorizon;
    vec4 camRight;
    vec4 camUp;
} cam;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in mat4 inModel;
layout(location = 7) in vec4 inTint;
layout(location = 8) in vec4 inUvRect; // offset.xy, scale.zw

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec3 vWorld;
layout(location = 3) out vec4 vTint;

void main() {
    vec4 world = inModel * vec4(inPos, 1.0);
    vWorld = world.xyz;
    vNormal = normalize((inModel * vec4(inNormal, 0.0)).xyz);
    vUv = inUvRect.xy + inUv * inUvRect.zw;
    vTint = inTint;
    gl_Position = cam.viewProj * world;
}
