#version 450
layout(set = 0, binding = 1) uniform texture2DArray uiPages;
layout(set = 0, binding = 2) uniform sampler samp;
layout(push_constant) uniform Push {
    vec2 viewport;
    float time;
    float page;
} push;

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) in vec4 vParams;
layout(location = 3) in flat uint vPage;

layout(location = 0) out vec4 outColor;

// Style bits mirrored from obsidian::ui.
const uint STYLE_GLINT = 1u << 1;
const uint STYLE_GRAYSCALE = 1u << 2;
const uint STYLE_ALPHA_TEST = 1u << 4;
const uint STYLE_FONT_SDF = 1u << 5;

void main() {
    uint page = min(vPage, 7u);
    vec4 tex = texture(sampler2DArray(uiPages, samp), vec3(vUv, float(page)));
    uint style = uint(vParams.z + 0.5);
    vec4 color = vColor;
    float alpha = tex.a * color.a;
    if ((style & STYLE_FONT_SDF) != 0u) {
        float cov = tex.a;
        float w = max(fwidth(cov), 0.02);
        float aa = clamp((cov - 0.5) / w + 0.5, 0.0, 1.0);
        alpha = aa * color.a;
    }
    if ((style & STYLE_ALPHA_TEST) != 0u && vParams.y >= 0.0 && tex.a < vParams.y) discard;
    vec3 rgb = tex.rgb * color.rgb;
    if ((style & STYLE_GRAYSCALE) != 0u) {
        float lum = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
        rgb = vec3(lum);
    }
    if ((style & STYLE_GLINT) != 0u) {
        float g = pow(max(sin((vUv.x + vUv.y) * 60.0 - push.time * 3.0), 0.0), 3.0);
        rgb += vec3(0.35, 0.3, 0.55) * g * tex.a;
    }
    if (alpha <= 0.001) discard;
    outColor = vec4(rgb * vParams.x, alpha);
}
