#version 450
// [UIT 0473] (dmv_scene.vert) The reference motion (previous minus current, render pixels) and the object id.
layout(set = 0, binding = 0) uniform U { mat4 vp, pvp; mat4 m[2], pm[2]; vec4 k; vec4 vpsz; } u;
layout(location = 0) in vec4 i_prev;
layout(location = 1) in vec4 i_cur;
layout(location = 0) out vec2 o_ref;
layout(location = 1) out uint o_id;
void main() {
    o_ref = (i_prev.xy / i_prev.w - i_cur.xy / i_cur.w) * 0.5 * u.vpsz.xy;
    o_id = uint(u.k.w);
}
