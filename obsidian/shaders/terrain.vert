#version 450

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color;
layout(location = 4) in uint in_material;

layout(push_constant) uniform Transform {
  mat4 view_projection;
} transform;

layout(location = 0) out vec3 fragment_normal;
layout(location = 1) out vec4 fragment_color;
layout(location = 2) out vec2 fragment_uv;
layout(location = 3) flat out uint fragment_material;

void main() {
  gl_Position = transform.view_projection * vec4(in_position, 1.0);
  fragment_normal = in_normal;
  fragment_color = in_color;
  fragment_uv = in_uv;
  fragment_material = in_material;
}
