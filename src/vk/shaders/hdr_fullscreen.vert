#version 450
// [UIT 0492] One triangle over the target, uv 0..1 (shaders/hdr_ui.frag).
layout(location = 0) out vec2 uv;
void main() {
    uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
