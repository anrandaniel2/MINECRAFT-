#version 450
layout(binding = 1) uniform sampler2D entity_texture;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) in float v_shade;
layout(location = 0) out vec4 out_color;

void main() {
    vec4 texel = texture(entity_texture, v_uv);
    if (texel.a < 0.35) {
        discard;
    }
    out_color = vec4(texel.rgb * v_color.rgb * v_shade, texel.a * v_color.a);
}
