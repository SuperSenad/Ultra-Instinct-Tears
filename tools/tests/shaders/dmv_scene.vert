#version 450
// [UIT 0473] A stand-in for a translated game vertex shader (tools/tests/test_dmv_gpu.c): rigid, skinned (two bones),
// instanced with wind sway, and procedural (from gl_VertexIndex) objects; clip space y up with z = (z + w) / 2, as the
// translator writes it. It also hands the fragment shader the previous frame's clip position computed directly from
// last frame's transforms: the reference motion the per-draw path must reproduce.
layout(set = 0, binding = 0) uniform U {
    mat4 vp, pvp;           // camera now / last frame (GL style, z in [-1, 1])
    mat4 m[2], pm[2];       // model (bone) matrices now / last frame
    vec4 k;                 // mode (0 rigid, 1 skinned, 2 instanced, 3 procedural quad), time now, time last frame, object id
    vec4 vpsz;              // viewport width, height as drawn (negative: flipped)
} u;
layout(location = 0) in vec4 a_pos;     // xyz, w: skin weight of bone 1
layout(location = 1) in vec4 a_inst;    // per instance: offset xyz, phase
layout(location = 0) out vec4 o_prev;
layout(location = 1) out vec4 o_cur;

vec4 world(mat4 m0, mat4 m1, float t) {
    int mode = int(u.k.x);
    vec4 p = vec4(a_pos.xyz, 1.0);
    if (mode == 3) {
        int v = gl_VertexIndex % 6;
        vec2 q = vec2(v == 1 || v == 2 || v == 4 ? 1.0 : 0.0, v == 2 || v == 4 || v == 5 ? 1.0 : 0.0);
        p = vec4(q - 0.5, 0.0, 1.0);
    }
    if (mode == 1) return (m0 * (1.0 - a_pos.w) + m1 * a_pos.w) * p;
    if (mode == 2) {
        p.x += sin(t * 3.0 + a_inst.w + float(gl_InstanceIndex) * 0.1) * 0.4 * p.y;
        return m0 * (p + vec4(a_inst.xyz, 0.0));
    }
    return m0 * p;
}
vec4 to_vk(vec4 c) { return vec4(c.x, c.y, (c.z + c.w) * 0.5, c.w); }
void main() {
    vec4 w = world(u.m[0], u.m[1], u.k.y), pw = world(u.pm[0], u.pm[1], u.k.z);
    gl_Position = to_vk(u.vp * w);
    o_cur = gl_Position;
    o_prev = to_vk(u.pvp * pw);
}
