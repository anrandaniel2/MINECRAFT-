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
layout(set = 0, binding = 1) uniform texture2D atlas;
layout(set = 0, binding = 2) uniform sampler samp;

layout(constant_id = 0) const float ALPHA_TEST = 0.0;

layout(location = 0) in vec2 vUv;
layout(location = 1) in float vLight;
layout(location = 2) in vec3 vWorld;
layout(location = 3) in flat uint vFace;

layout(location = 0) out vec4 outColor;

vec3 srgbToLinear(vec3 c) {
    vec3 lo = c / 12.92;
    vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(lo, hi, step(vec3(0.04045), c));
}
vec3 linearToSrgb(vec3 c) {
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}

void main() {
    vec4 tex = texture(sampler2D(atlas, samp), vUv);
    if (ALPHA_TEST > 0.0 && tex.a < ALPHA_TEST) discard;
    vec3 linear = srgbToLinear(tex.rgb) * vLight;
    float dist = length(vWorld - cam.cameraPos.xyz);
    float f = smoothstep(cam.fogColor.w, cam.fogParams.x, dist);
    vec3 fogLinear = srgbToLinear(cam.fogColor.rgb);
    linear = mix(linear, fogLinear, f);
    outColor = vec4(linearToSrgb(linear) * cam.fogParams.w, tex.a);
}
