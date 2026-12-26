#version 450
layout(binding = 1) uniform sampler2D particle_texture;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 0) out vec4 out_color;

void main() {
    vec4 texel = texture(particle_texture, v_uv);
    if (texel.a < 0.05) {
        discard;
    }
    out_color = texel * v_color;
}
