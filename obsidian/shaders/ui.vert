#version 450
layout(push_constant) uniform Push {
    vec2 viewport; // pixels
    float time;
    float page;
} push;

layout(location = 0) in vec4 inPos;    // x, y (premultiplied by w), clipZ, clipW
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec4 inParams; // modelLight, alphaCutoff, styleFlags, page

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) out vec4 vParams;
layout(location = 3) out flat uint vPage;

void main() {
    vec2 ndc = vec2(
        inPos.x / push.viewport.x * 2.0 - inPos.w,
        inPos.w - inPos.y / push.viewport.y * 2.0);
    gl_Position = vec4(ndc, inPos.z, inPos.w);
    vUv = inUv;
    vColor = inColor;
    vParams = inParams;
    vPage = uint(push.page + 0.5);
}
