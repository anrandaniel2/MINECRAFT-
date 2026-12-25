#version 450
// UI vertex stage: pixel positions to clip space. The origin is the top-left of the surface.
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

layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;

void main() {
    vec2 normalized = in_position * frame.screen.zw;
    gl_Position = vec4(normalized * 2.0 - 1.0, 0.0, 1.0);
    v_uv = in_uv;
    v_color = in_color;
}
