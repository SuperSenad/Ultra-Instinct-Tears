/* [UIT 0491] The camera jitter's maths (src/gfx/uit_camjit_math.h): which cameras take it, that the projection and the
 * view-projection move the picture by the same shift as the viewport jitter would, and that taking it out restores them.
 *   cc -O1 -Wall -Isrc/gfx tools/tests/test_camjit.c -lm -o /tmp/t/camjit && /tmp/t/camjit */
#include <stdio.h>
#include "uit_camjit_math.h"

static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
static void mul(const float *m, const float *v, float *o) { for (int r = 0; r < 4; r++) o[r] = m[4*r]*v[0] + m[4*r+1]*v[1] + m[4*r+2]*v[2] + m[4*r+3]*v[3]; }
static void mm(const float *a, const float *b, float *o) { for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) { float s = 0; for (int k = 0; k < 4; k++) s += a[4*r+k] * b[4*k+c]; o[4*r+c] = s; } }

int main(void) {
    const uint32_t cw = 1920, ch = 1080;
    float asp = (float)cw / ch, f = 1.0f / tanf(0.5f), n = 0.1f, fr = 1000.0f;
    float P[16] = {f / asp, 0, 0, 0, 0, f, 0, 0, 0, 0, -(fr + n) / (fr - n), -2 * fr * n / (fr - n), 0, 0, -1, 0};
    CHECK(ucj_scene_camera(P, asp));
    float Q[16]; for (int i = 0; i < 16; i++) Q[i] = P[i];
    Q[2] = -0.6f; CHECK(!ucj_scene_camera(Q, asp));                   // the inventory's off-centre camera
    Q[2] = 0; Q[14] = 0; Q[15] = 1; CHECK(!ucj_scene_camera(Q, asp));   // orthographic (shadow cascades)
    CHECK(!ucj_scene_camera(P, 4.0f / 3));                              // another aspect (a half-size copy keeps it)
    float V[16] = {1, 0, 0, 2, 0, 1, 0, -1, 0, 0, 1, -5, 0, 0, 0, 1}, VP[16];
    mm(P, V, VP);
    double jx = 0.25, jy = -0.375;   // viewport shift, pixels right / down
    float sx, sy; ucj_offset(jx, jy, cw, ch, &sx, &sy);
    float Pj[16], VPj[16]; for (int i = 0; i < 16; i++) Pj[i] = P[i], VPj[i] = VP[i];
    ucj_jitter_p(Pj, sx, sy); ucj_jitter_vp(VPj, sx, sy);
    float VPp[16]; mm(Pj, V, VPp);   // the VP the jittered projection gives = the jittered VP
    for (int i = 0; i < 16; i++) CHECK(fabsf(VPp[i] - VPj[i]) < 1e-4f);
    float pt[4] = {0.3f, -0.2f, -7.0f, 1}, a[4], b[4], va[4];
    mul(V, pt, va); mul(P, va, a); mul(Pj, va, b);
    // the picture moved by (jx right, jy down) pixels; GL clip: y up
    double px = (b[0] / b[3] - a[0] / a[3]) * cw / 2, py = -(b[1] / b[3] - a[1] / a[3]) * ch / 2;
    CHECK(fabs(px - jx) < 1e-3 && fabs(py - jy) < 1e-3);
    ucj_unjitter_p(Pj, sx, sy); ucj_unjitter_vp(VPj, sx, sy);
    for (int i = 0; i < 16; i++) CHECK(fabsf(Pj[i] - P[i]) < 1e-6f && fabsf(VPj[i] - VP[i]) < 1e-4f);
    CHECK(Pj[2] == 0.0f && Pj[6] == 0.0f);   // exactly the game's own centre terms back (the walk compares them exactly)
    printf(fails ? "%d failed\n" : "ok: camera jitter maths\n", fails);
    return fails != 0;
}
