#version 450
// Terrain fragment stage: nearest-sampled atlas colour, sky+block light blend, ambient occlusion,
// biome tint and exponential fog. No shadow map on mobile: the sun term is folded into the light.
layout(binding = 0, std140) uniform Frame {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 shadow_view_projection;
    vec4 camera_position;
    vec4 fog;
    vec4 lighting;
    vec4 screen;
    vec4 sun;
    vec4 ui;
} frame;
layout(binding = 1) uniform sampler2D terrain_atlas;

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec2 v_light;
layout(location = 2) in vec4 v_tint;
layout(location = 3) in float v_ao;
layout(location = 4) in float v_fog;
layout(location = 5) in vec3 v_world;

layout(location = 0) out vec4 out_color;

void main() {
    vec2 atlas_size = vec2(textureSize(terrain_atlas, 0));
    vec4 texel = texture(terrain_atlas, v_uv / atlas_size);
    if (texel.a < 0.35) {
        discard;
    }
    float sky = v_light.x / 15.0;
    float block = v_light.y / 15.0;
    // Bedrock's light curve: sky light is scaled by daylight, block light is additive and warm.
    float luminance = max(sky * frame.lighting.z + block * 0.85, 0.03);
    vec3 tinted = texel.rgb * v_tint.rgb;
    vec3 lit = tinted * luminance * (0.55 + 0.45 * v_ao);
    vec3 fogged = mix(lit, vec3(0.62, 0.76, 0.90), v_fog * frame.fog.w);
    out_color = vec4(fogged, texel.a * v_tint.a);
}
