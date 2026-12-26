#version 450
layout(set = 0, binding = 0) uniform Camera {
    mat4 viewProj;
    mat4 invViewProj;
    vec4 cameraPos;   // xyz, time
    vec4 sunDir;      // xyz, dayTime
    vec4 fogColor;    // rgb, fogNear
    vec4 fogParams;   // fogFar, viewportW, viewportH, exposure
    vec4 skyZenith;
    vec4 skyHorizon;
    vec4 camRight;
    vec4 camUp;
} cam;

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in float inLight;
layout(location = 3) in float inFace;

layout(location = 0) out vec2 vUv;
layout(location = 1) out float vLight;
layout(location = 2) out vec3 vWorld;
layout(location = 3) out flat uint vFace;

void main() {
    vUv = inUv;
    vLight = inLight;
    vWorld = inPos;
    vFace = uint(inFace + 0.5);
    gl_Position = cam.viewProj * vec4(inPos, 1.0);
}
