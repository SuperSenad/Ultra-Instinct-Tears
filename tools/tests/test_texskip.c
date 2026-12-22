// [UIT 0559] Keeping the texture set of the draw before (src/gfx/vkb_texskip.h): a model of a recording thread with random
// binds, passes, submissions, registrations by the game and storage pointers that change in memory. The set a draw
// ends up with must be the one worked out from scratch. Leaving out any one part of the key must be caught.
//   cc -O2 -Wall -Werror -Isrc/gfx tools/tests/test_texskip.c -o /tmp/texskip && /tmp/texskip
#include <stdio.h>
#include <string.h>
#include "vkb_texskip.h"
static uint32_t rs;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs % n; }
static uint64_t mix(uint64_t h, uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); return h * 0xff51afd7ed558ccdull; }
enum { B_NONE, B_PASS, B_VER, B_SHADER, B_GEN, B_SEQ, B_SAMP, B_SBUF, B_HDR, B_VIEW, B_N };
static const char *const nm[B_N] = {"none", "pass", "handles", "shaders", "descriptor memory", "registry", "samplers", "storage buffers", "hdr", "sharper levels"};
static long run(int brk, long *kept) {
    static const int shader[4] = {0};
    rs = 777 + (uint32_t)brk;
    uint64_t view = 1, tex[3] = {1, 2, 3}, reg[8] = {0}, past[8] = {0}, ptr = 5, layout = 0, samp = 1, seq = 1, ver = 1, pass = 1, sub = 1, gen = 1, asof = 0;
    int vs = 0, fs = 1, hdr = 0, exact = 1;
    ts_memo m; memset(&m, 0, sizeof m);
    long wrong = 0;
    for (long i = 0; i < 400000; i++) {
        switch (rnd(24)) {
        case 0: { int k = (int)rnd(3); uint64_t h = 1 + rnd(7); if (tex[k] != h) { tex[k] = h; if (brk != B_VER) ver++; } break; }
        case 1: { int s = (int)rnd(4); if (rnd(2)) vs = s; else fs = s; break; }
        case 2: reg[rnd(8)]++; seq++; break;                          // the game registers a texture now
        case 3: samp++; break;
        case 4: ptr = rnd(4); break;                                  // a pointer in game memory
        case 5: layout++; pass++; break;                              // a pass ended, images changed
        case 6: gen++; break;
        case 9: view++; break;
        case 7: if (!rnd(8)) hdr ^= 1; break;
        case 8: sub++; pass++; asof = seq; exact = rnd(4) != 0; memcpy(past, reg, sizeof reg); break;
        }
        const uint64_t *r = exact ? past : reg;                       // certain for the submission's moment, or the current one
        uint64_t h = mix(mix(mix(mix(layout, (uint64_t)vs), (uint64_t)fs), samp), (uint64_t)hdr);
        h = mix(h, view);
        for (int k = 0; k < 3; k++) h = mix(mix(h, tex[k]), r[tex[k]]);
        ts_sbuf sb = {ptr, 0, 16, 9};
        h = mix(mix(mix(h, ptr), gen), sub);
        ts_key k = {1, brk == B_PASS ? 0 : pass, sub, brk == B_GEN ? 0 : gen, asof, seq, brk == B_SAMP ? 0 : samp, brk == B_VIEW ? 0 : view, ver,
                    brk == B_SHADER ? shader : &shader[vs], brk == B_SHADER ? shader : &shader[fs], brk == B_HDR ? 0 : hdr};
        if (ts_same(&m, &k) && (brk == B_SBUF || ts_sbuf_same(&m, &sb, 1))) { ++*kept; if (m.set != h) wrong++; continue; }
        m.k = k; m.ok = 1; m.loose = brk == B_SEQ ? 0 : !exact; m.nsb = 1; m.sb[0] = sb; m.set = h;
    }
    return wrong;
}
int main(void) {
    int fails = 0;
    for (int b = 0; b < B_N; b++) {
        long kept = 0, w = run(b, &kept);
        int ok = b == B_NONE ? !w && kept > 50000 : w > 0;
        printf("%-18s kept %ld, wrong %ld: %s\n", nm[b], kept, w, ok ? "ok" : "FAIL");
        fails += !ok;
    }
    printf(fails ? "%d FAILED\n" : "all ok\n", fails);
    return fails != 0;
}
