// [UIT 0549] Leaving out state a draw did not change (src/gfx/vkb_drawskip.h): a model of the replayer with random state
// commands, draws, command buffers and state reloads. What the "driver" has must equal the game's state at every draw.
// Broken variants must be caught: a change that does not bump the version, a new command buffer ignored, the first
// setting of a value equal to the zeros it starts with.
//   cc -O2 -Isrc/gfx tools/tests/test_drawskip.c -o /tmp/drawskip && /tmp/drawskip
#include <stdio.h>
#include <stdlib.h>
#include "vkb_drawskip.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static uint32_t rs;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs % n; }
typedef struct { uint32_t f[12]; int has[12]; } state;
typedef struct { state s; uint32_t ncolor, w, h, topo, jit; float jx; } drv;
static long run(int breakit, long *skipped) {
    rs = 4242;
    state s; memset(&s, 0, sizeof s);
    uint64_t ver = 1, rec = 1;
    dsk_dyn last; memset(&last, 0, sizeof last);
    drv d; memset(&d, 0xff, sizeof d);
    long wrong = 0; *skipped = 0;
    for (long i = 0; i < 400000; i++) {
        uint32_t a = rnd(100);
        if (a < 25) {
            int k = (int)rnd(12); uint32_t v = rnd(3);
            if (breakit == 1 && !rnd(50)) { s.f[k] = v; s.has[k] = 1; }
            else if (breakit == 3) { int one = 1; dsk_put(&ver, &s.f[k], &v, 4, &one); s.has[k] = 1; }
            else dsk_put(&ver, &s.f[k], &v, 4, &s.has[k]);
        } else if (a == 25) { rec++; memset(&d, 0xff, sizeof d); }           // a new command buffer has nothing set
        else if (a == 26) { memset(&s, 0, sizeof s); ver++; }                // vkb_state_reset / load
        else {
            uint32_t nc = 1 + (rnd(40) == 0), w = rnd(60) ? 1600 : 800, tp = rnd(30) == 0, jit = rnd(20) == 0; float jx = jit ? (float)rnd(3) : (float)i;
            dsk_dyn now = {breakit == 2 ? 1 : rec, ver, nc, w, 900, tp, jit, jx, 0};
            if (dsk_dyn_same(&last, &now)) ++*skipped;
            else { drv n; memset(&n, 0, sizeof n); n.s = s; n.ncolor = nc; n.w = w; n.h = 900; n.topo = tp; n.jit = jit; n.jx = jit ? jx : 0; d = n; }
            last = now;
            if (memcmp(&d.s, &s, sizeof s) || d.ncolor != nc || d.w != w || d.topo != tp || d.jit != jit || (jit && d.jx != jx)) wrong++;
        }
    }
    return wrong;
}
int main(void) {
    long sk;
    CHECK(run(0, &sk) == 0); CHECK(sk > 100000);
    printf("draws with nothing to do: %ld\n", sk);
    for (int b = 1; b <= 3; b++) { long k; CHECK(run(b, &k) > 0); }
    dsk_vin a = {1, 2, &sk, 3}, b = a;
    CHECK(dsk_vin_same(&a, &b)); b.ints = 4; CHECK(!dsk_vin_same(&a, &b)); b = a; b.vs = 0; CHECK(!dsk_vin_same(&a, &b));
    b = a; b.rec = 2; CHECK(!dsk_vin_same(&a, &b)); b = a; b.ver = 9; CHECK(!dsk_vin_same(&a, &b));
    printf(fails ? "drawskip: %d FAILED\n" : "drawskip: all passed\n", fails);
    return fails != 0;
}
