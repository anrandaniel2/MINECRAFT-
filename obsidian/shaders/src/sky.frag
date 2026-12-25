#version 450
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

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

void main() {
    // Vertical gradient from horizon haze to zenith blue, scaled by daylight.
    vec3 horizon = vec3(0.62, 0.76, 0.90);
    vec3 zenith = vec3(0.30, 0.55, 0.92);
    float t = clamp(v_uv.y, 0.0, 1.0);
    vec3 color = mix(horizon, zenith, t) * max(frame.lighting.z, 0.08);
    out_color = vec4(color, 1.0);
}
