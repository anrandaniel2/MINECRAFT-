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

layout(location = 0) in vec2 vNdc;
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
    vec4 farPoint = cam.invViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 ray = normalize(farPoint.xyz / max(farPoint.w, 1e-6) - cam.cameraPos.xyz);
    if (!isinf(ray.x) && !isnan(ray.x) && length(ray) < 0.001) ray = vec3(0.0, 1.0, 0.0);
    float up = clamp(ray.y, -1.0, 1.0);
    vec3 zenith = srgbToLinear(cam.skyZenith.rgb);
    vec3 horizon = srgbToLinear(cam.skyHorizon.rgb);
    float day = clamp(cam.sunDir.w * 1.6 + 0.35, 0.25, 1.15);
    vec3 gradient = mix(horizon, zenith, pow(clamp(up, 0.0, 1.0), 0.55));
    if (up < 0.0) gradient = mix(horizon, srgbToLinear(cam.fogColor.rgb), clamp(-up * 3.0, 0.0, 1.0));
    vec3 sunDirN = normalize(cam.sunDir.xyz);
    float sunAmount = max(dot(ray, sunDirN), 0.0);
    vec3 sun = vec3(1.0, 0.9, 0.7) * (pow(sunAmount, 800.0) * 3.0 + pow(sunAmount, 24.0) * 0.18);
    vec3 col = (gradient * day + sun * clamp(cam.sunDir.w + 0.4, 0.0, 1.0));
    // Stars at night (cheap hash sparkle).
    if (cam.sunDir.w < 0.15 && up > 0.05) {
        vec3 cell = floor(ray * 220.0);
        float h = fract(sin(dot(cell, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
        if (h > 0.997) col += vec3(0.6) * (0.15 - cam.sunDir.w);
    }
    outColor = vec4(linearToSrgb(col) * cam.fogParams.w, 1.0);
}
