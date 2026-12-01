// [UIT 0473] Box test of the per-draw motion bookkeeping (src/gfx/vkb_dmv.h): spans, slots and halves, the budget,
// pairing by key 1 / key 2 and by order among copies, no double pairing, instance changes, a forgotten frame, and the
// CPU time of a 1,500-draw frame.
// cc -O2 -Wall -Werror -Isrc/gfx tools/tests/test_dmv.c -o /tmp/t && /tmp/t
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "vkb_dmv.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static dmv_in mk(int i) {
    dmv_in d = {0};
    d.vs = 100 + (uint64_t)(i % 7); d.fs = 200 + (uint64_t)(i % 5);
    d.ibuf = 0x10000000ull + (uint64_t)i * 0x1000; d.vbuf0 = 0x20000000ull + (uint64_t)i * 0x4000;
    d.count = 300 + (uint32_t)i * 3; d.itype = DMV_IT_U16; d.first = 0; d.ninst = 1; d.vb_elems = 200 + (uint32_t)i;
    return d;
}

int main(void) {
    static dmv_state s;
    dmv_out o;
    uint32_t vlo, ilo;
    // spans
    dmv_in d = mk(0);
    CHECK(dmv_span(&d, &vlo, &ilo) == 200 && vlo == 0);
    d.first = 50; CHECK(dmv_span(&d, &vlo, &ilo) == 150 && vlo == 50);
    d.first = 300; CHECK(dmv_span(&d, &vlo, &ilo) == 0);
    d = mk(0); d.vb_elems = 0; CHECK(dmv_span(&d, &vlo, &ilo) == 65536);
    d.itype = DMV_IT_U8; CHECK(dmv_span(&d, &vlo, &ilo) == 256);
    d.itype = DMV_IT_U32; CHECK(dmv_span(&d, &vlo, &ilo) == 0);   // unbounded: no slot
    d.vb_elems = 5000; CHECK(dmv_span(&d, &vlo, &ilo) == 5000);
    d.itype = DMV_NONINDEXED; d.first = 12; d.count = 6; d.base_instance = 3; CHECK(dmv_span(&d, &vlo, &ilo) == 6 && vlo == 12 && ilo == 3);
    d.vb_elems = 2000000; d.itype = DMV_IT_U32; d.first = 0; CHECK(dmv_span(&d, &vlo, &ilo) == 0);   // over DMV_SPAN_MAX

    // two identical frames: everything pairs by key 1, in the other half
    dmv_init(&s, 1u << 20);
    uint32_t off1[64];
    dmv_frame_begin(&s);
    for (int i = 0; i < 64; i++) { dmv_in x = mk(i); CHECK(dmv_assign(&s, &x, &o)); CHECK(o.prev == DMV_NONE); off1[i] = o.off; CHECK(o.off < s.cap); }
    CHECK(off1[1] == off1[0] + 1 + 200);   // header + span
    dmv_frame_begin(&s);
    for (int i = 0; i < 64; i++) {
        dmv_in x = mk(i); dmv_assign(&s, &x, &o);
        CHECK(o.prev == off1[i] && o.how == 1 && o.off >= s.cap && o.stamp == 2);
    }
    CHECK(s.n_k1 == 64 && s.n_k2 == 0);
    // buffers moved (a new allocation): key 2, still in order
    dmv_frame_begin(&s);
    s.n_k1 = s.n_k2 = 0;
    for (int i = 0; i < 64; i++) {
        dmv_in x = mk(i); x.ibuf += 0x800000; x.vbuf0 += 0x800000;
        dmv_assign(&s, &x, &o);
        CHECK(o.prev != DMV_NONE && o.how == 2);
    }
    CHECK(s.n_k2 == 64);
    // copies of one model (same key): the n-th pairs with the n-th; an inserted new draw pairs with nothing
    dmv_init(&s, 1u << 20);
    uint32_t c[5];
    dmv_frame_begin(&s);
    for (int i = 0; i < 5; i++) { dmv_in x = mk(3); dmv_assign(&s, &x, &o); c[i] = o.off; }
    dmv_frame_begin(&s);
    for (int i = 0; i < 6; i++) {
        dmv_in x = i == 2 ? mk(40) : mk(3);
        dmv_assign(&s, &x, &o);
        if (i == 2) CHECK(o.prev == DMV_NONE);
        else CHECK(o.prev == c[i < 2 ? i : i - 1]);
    }
    // the sixth copy has no partner (only five last frame)
    // no double pairing: a draw found by key 1 is not taken again by another draw's key 2
    dmv_init(&s, 1u << 20);
    dmv_frame_begin(&s);
    dmv_in a = mk(9); dmv_assign(&s, &a, &o); uint32_t pa = o.off;
    dmv_frame_begin(&s);
    dmv_in a2 = mk(9); a2.ibuf += 0x100; dmv_assign(&s, &a2, &o); CHECK(o.prev == pa && o.how == 2);   // moved: key 2
    dmv_in a3 = mk(9); dmv_assign(&s, &a3, &o); CHECK(o.prev == DMV_NONE);   // key 1 would find it: taken already
    // instance count changes: no pair; same count: instance i with instance i
    dmv_init(&s, 1u << 20);
    dmv_frame_begin(&s);
    dmv_in g = mk(5); g.ninst = 400; g.itype = DMV_NONINDEXED; g.count = 12; dmv_assign(&s, &g, &o); uint32_t pg = o.off;
    CHECK(s.used == 1 + 12 * 400);
    dmv_frame_begin(&s);
    g.ninst = 401; dmv_assign(&s, &g, &o); CHECK(o.prev == DMV_NONE);
    dmv_frame_begin(&s);   // the 401 frame is the last now; 400 again does not pair with it either
    g.ninst = 400; dmv_assign(&s, &g, &o); CHECK(o.prev == DMV_NONE);
    dmv_frame_begin(&s);
    dmv_assign(&s, &g, &o); CHECK(o.prev != DMV_NONE && o.ninst == 400);
    (void)pg;
    // budget: a small buffer fills; what does not fit gets no slot; halves never overlap
    dmv_init(&s, 1000);
    dmv_frame_begin(&s);
    int got = 0;
    for (int i = 0; i < 20; i++) { dmv_in x = mk(i); got += dmv_assign(&s, &x, &o); if (o.off != DMV_NONE) CHECK(o.off + 1 + o.span <= 1000); }
    CHECK(got == 4 && s.n_budget == 16 && s.used <= 1000);   // 201 + 202 + 203 + 204 = 810; the fifth needs 205
    dmv_frame_begin(&s);
    for (int i = 0; i < 20; i++) { dmv_in x = mk(i); dmv_assign(&s, &x, &o); if (o.off != DMV_NONE) CHECK(o.off >= 1000 && o.off + 1 + o.span <= 2000); }
    // a frame DLSS did not finish: nothing pairs with it
    dmv_forget(&s);
    dmv_frame_begin(&s);
    { dmv_in x = mk(0); dmv_assign(&s, &x, &o); CHECK(o.prev == DMV_NONE); }
    // many copies: the counter table holds
    dmv_init(&s, 1u << 22);
    dmv_frame_begin(&s);
    for (int i = 0; i < 3000; i++) { dmv_in x = mk(i % 50); x.count = 30; x.vb_elems = 20; dmv_assign(&s, &x, &o); CHECK(o.off != DMV_NONE); }
    dmv_frame_begin(&s);
    int paired = 0;
    for (int i = 0; i < 3000; i++) { dmv_in x = mk(i % 50); x.count = 30; x.vb_elems = 20; dmv_assign(&s, &x, &o); paired += o.prev != DMV_NONE; }
    CHECK(paired == 3000);
    // CPU time: 1,500 candidate draws a frame
    dmv_init(&s, 1u << 22);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int frames = 400;
    for (int f = 0; f < frames; f++) {
        dmv_frame_begin(&s);
        for (int i = 0; i < 1500; i++) { dmv_in x = mk(i % 600); x.count = 90; x.vb_elems = 60; dmv_assign(&s, &x, &o); }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double us = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 1e3 / frames;
    printf("CPU: %.1f us a frame for 1500 draws (%.0f ns a draw, including the frame's table clear)\n", us, us * 1000 / 1500);
    CHECK(us < 3000);
    if (fails) { printf("test_dmv: %d failure(s)\n", fails); return 1; }
    printf("test_dmv: all passed\n");
    return 0;
}
