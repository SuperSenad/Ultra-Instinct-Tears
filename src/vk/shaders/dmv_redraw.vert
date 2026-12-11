#version 450
// [UIT 0473] TOTK_DLSS_DRAW_MV (src/gfx/vkb_dlss.c): a draw of the scene drawn again into the per-draw motion target,
// from the clip positions its vertex shader stored this frame and last frame (src/gfx/vkb_spv.c vkb_spv_pos_store,
// slots from src/gfx/vkb_dmv.h). Each slot starts with a header the GPU wrote, (stamp, span, instances, stamp): when
// either frame's header is not the one expected (the draw was not drawn), every vertex is put behind the near plane
// and nothing is drawn, so the camera motion stays there.
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Pos { vec4 v[]; };
layout(push_constant) uniform P {
    uvec2 cur, prev;   // the two slots' addresses (their headers)
    uvec4 r;           // span, vlo, ilo, instances
    uvec4 s;           // stamp (this frame), 0, 0, 0
    vec4 v;            // viewport width and height as drawn (height negative: flipped), depth tolerance (relative), largest motion (px)
    vec4 d;            // the viewport's depth range (min, max)
} p;
layout(location = 0) out vec4 o_cur;
layout(location = 1) out vec4 o_prev;

bool header_ok(vec4 h, uint stamp) {
    return floatBitsToUint(h.x) == stamp && floatBitsToUint(h.y) == p.r.x && floatBitsToUint(h.z) == p.r.w;
}
void main() {
    uint d = uint(gl_VertexIndex) - p.r.y, i = uint(gl_InstanceIndex) - p.r.z;
    Pos c = Pos(p.cur), q = Pos(p.prev);
    if (d >= p.r.x || i >= p.r.w || !header_ok(c.v[0], p.s.x) || !header_ok(q.v[0], p.s.x - 1u)) {
        gl_Position = vec4(0.0, 0.0, -2.0, 1.0);   // clipped
        o_cur = o_prev = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    uint k = 1u + i * p.r.x + d;
    vec4 a = c.v[k], b = q.v[k];
    gl_Position = a;
    o_cur = a;
    o_prev = b;
}
