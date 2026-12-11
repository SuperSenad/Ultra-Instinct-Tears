// [UIT 0491] The pure parts of uit_camjit.c (tools/tests/test_camjit.c): which cameras take the offset, adding it,
// taking it out again. Matrices row major (the game's camera blocks: P at block offset 0x70, VP at 0x30, as vec4 rows).
#pragma once
#include <math.h>
#include <stdint.h>

// a perspective (w = -z), symmetric camera with the scene's aspect (w / h)
static inline int ucj_scene_camera(const float *p, float aspect) {
    if (p[14] != -1.0f || p[15] != 0.0f || p[2] != 0.0f || p[6] != 0.0f || !(p[0] > 0.0f) || !(aspect > 0)) return 0;
    return fabsf(p[5] / p[0] - aspect) <= 0.01f * aspect;
}
// the offset for viewport shift (jx right, jy down) render pixels on a cw x ch scene, in clip units (y up)
static inline void ucj_offset(double jx, double jy, uint32_t cw, uint32_t ch, float *sx, float *sy) {
    *sx = cw ? (float)(2.0 * jx / cw) : 0.0f;
    *sy = ch ? (float)(-2.0 * jy / ch) : 0.0f;
}
// add: x_clip += sx w, y_clip += sy w (w = -z: the projection's centre terms take -sx, -sy; the VP's rows 0, 1 take
// sx, sy times its row 3)
static inline void ucj_jitter_p(float *p, float sx, float sy) { p[2] -= sx, p[6] -= sy; }
static inline void ucj_jitter_vp(float *vp, float sx, float sy) {
    for (int k = 0; k < 4; k++) vp[k] += sx * vp[12 + k], vp[4 + k] += sy * vp[12 + k];
}
static inline void ucj_unjitter_p(float *p, float sx, float sy) { p[2] += sx, p[6] += sy; }
static inline void ucj_unjitter_vp(float *vp, float sx, float sy) {
    for (int k = 0; k < 4; k++) vp[k] -= sx * vp[12 + k], vp[4 + k] -= sy * vp[12 + k];
}
