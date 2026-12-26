#version 450
layout(push_constant) uniform Push {
    mat4 model;
    vec4 tint;
} pc;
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
layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;
layout(location = 2) out float v_shade;

void main() {
    vec4 world = pc.model * vec4(in_position, 1.0);
    gl_Position = frame.view_projection * world;
    v_uv = in_uv;
    v_color = in_color * pc.tint;
    // Hemisphere shading from the model normal; cheap and stable on mobile.
    v_shade = 0.6 + 0.4 * max(normalize(mat3(pc.model) * in_normal).y, 0.0);
}
