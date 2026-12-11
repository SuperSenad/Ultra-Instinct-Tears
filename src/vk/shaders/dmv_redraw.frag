#version 450
// [UIT 0473] (dmv_redraw.vert) Where this surface is the one in the scene's depth (within the tolerance), its motion in
// render pixels, previous minus current like the camera motion (dlss_mv.comp), from the two clip positions. They are
// before the viewport, so the DLSS jitter (a viewport shift) is not in the motion. The previous depth goes to the second
// target for the reactive hint. A motion larger than the limit (a wrong pair) is left to the camera motion.
layout(binding = 0) uniform sampler2D scene_depth;
layout(push_constant) uniform P { uvec2 cur, prev; uvec4 r; uvec4 s; vec4 v; vec4 d; } p;
layout(location = 0) in vec4 i_cur;
layout(location = 1) in vec4 i_prev;
layout(location = 0) out vec2 o_mv;
layout(location = 1) out float o_pdepth;

void main() {
    float zs = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    if (abs(gl_FragCoord.z - zs) > p.v.z * max(zs, 1e-3) || i_cur.w <= 0.0 || i_prev.w <= 0.0) discard;   // tolerance: relative
    vec2 nc = i_cur.xy / i_cur.w, np = i_prev.xy / i_prev.w;
    vec2 m = (np - nc) * 0.5 * p.v.xy;
    if (any(isnan(m)) || any(isinf(m)) || length(m) > p.v.w) discard;
    o_mv = m;
    o_pdepth = clamp(i_prev.z / i_prev.w, 0.0, 1.0) * (p.d.y - p.d.x) + p.d.x;
}
