#version 450
// Terrain vertex stage: column-local position through the model matrix, atlas texel coordinates to
// UV, packed light and tint handed to the fragment stage.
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
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_light;
layout(location = 3) in vec4 in_tint;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec2 v_light;
layout(location = 2) out vec4 v_tint;
layout(location = 3) out float v_ao;
layout(location = 4) out float v_fog;
layout(location = 5) out vec3 v_world;

void main() {
    vec4 world = pc.model * vec4(in_position, 1.0);
    gl_Position = frame.view_projection * world;
    // The atlas extent is the screen uniform's inverse: the renderer binds the atlas as a
    // 16-tile-wide grid, so UVs are texel coordinates divided by the atlas size.
    v_uv = in_uv;
    v_light = in_light;
    v_tint = pc.tint * in_tint;
    v_ao = in_tint.a;
    v_world = world.xyz;
    float distance = length(world.xyz - frame.camera_position.xyz);
    v_fog = clamp((distance - frame.fog.x) / max(frame.fog.y - frame.fog.x, 1.0), 0.0, 1.0);
}
