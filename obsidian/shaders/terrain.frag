#version 450

layout(location = 0) in vec3 fragment_normal;
layout(location = 1) in vec4 fragment_color;
layout(location = 2) in vec2 fragment_uv;
layout(location = 3) flat in uint fragment_material;
layout(location = 0) out vec4 out_color;

void main() {
  // A small, deterministic lighting model for the native terrain pipeline.
  // Texture atlas sampling and material-specific effects are separate stages.
  float facing = abs(normalize(fragment_normal).z);
  float light = 0.45 + 0.55 * facing;
  vec3 uv_pattern = vec3(fract(fragment_uv.x) * 0.04 + 0.96,
                         fract(fragment_uv.y) * 0.04 + 0.96, 1.0);
  out_color = vec4(fragment_color.rgb * light * uv_pattern, fragment_color.a);
}
