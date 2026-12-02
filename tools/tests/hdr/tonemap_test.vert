#version 450
// [UIT 0492] tools/tests/hdr/offscreen.c: one triangle over the target, the uv as the game's vertex shader hands it (vec4)
layout(location = 0) out vec4 uv;
void main() {
    vec2 t = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    uv = vec4(t, 0.0, 1.0);
    gl_Position = vec4(t * 2.0 - 1.0, 0.0, 1.0);
}
