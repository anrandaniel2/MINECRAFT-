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

layout(location = 0) in vec2 inCorner;       // -1..1 quad corner (per-vertex)
layout(location = 1) in vec4 inCenterSize;   // xyz center, w size (per-instance)
layout(location = 2) in vec4 inColor;        // per-instance

layout(location = 0) out vec2 vCorner;
layout(location = 1) out vec4 vColor;

void main() {
    vec3 world = inCenterSize.xyz
        + (cam.camRight.xyz * inCorner.x + cam.camUp.xyz * inCorner.y) * inCenterSize.w;
    vCorner = inCorner;
    vColor = inColor;
    gl_Position = cam.viewProj * vec4(world, 1.0);
}
