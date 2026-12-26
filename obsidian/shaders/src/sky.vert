#version 450
// Full-screen triangle; the fragment stage paints the gradient.
layout(location = 0) out vec2 v_uv;

void main() {
    vec2 positions[3] = vec2[](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
    gl_Position = vec4(positions[gl_VertexIndex], 0.999999, 1.0);
    v_uv = positions[gl_VertexIndex] * 0.5 + 0.5;
}
