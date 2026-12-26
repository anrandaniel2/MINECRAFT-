#version 450
layout(location = 0) in vec2 vCorner;
layout(location = 1) in vec4 vColor;
layout(location = 0) out vec4 outColor;

vec3 linearToSrgb(vec3 c) {
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}

void main() {
    float d = length(vCorner);
    float alpha = smoothstep(1.0, 0.35, d) * vColor.a;
    if (alpha < 0.01) discard;
    outColor = vec4(linearToSrgb(vColor.rgb), alpha);
}
