// [UIT 0520] Box test for src/gfx/vkb_bmerge.h (barrier merge after pass ends, UIT 0478 / 0518 / 0520).
//   cc -O2 -Wall -Wextra -Isrc/gfx tools/tests/test_bmerge.c -o /tmp/tbm && /tmp/tbm
// A model of what backend_vk.c records in one command buffer: draws (a pass begins), game barriers (merged into the
// pass when the clean state is set, else the pass ends and a full barrier follows), uniform updates kept as overlays
// (pending) or taken the old way (pass end, full barrier, the write, full barrier), draws that read pending bytes (the
// early end), dispatches and copies (pass end, then a write outside a pass), target changes, and the pending copies at
// each pass end (nothing, copies between two full barriers, or work without the closing barrier). The truth: whether
// a GPU write outside a pass was recorded after the last full barrier. A merge while that is so would let a later
// draw miss the write: the rule under test must never allow it. Rules: the one in vkb_bmerge.h, the one of test build
// 13 (only the listed ends keep the state; correct, fewer merges), and two wrong ones that must be caught.
#include <stdio.h>
#include <stdint.h>
#include "vkb_bmerge.h"

enum { E_SET_RT, E_BARRIER, E_UPDATE, E_DISPATCH, E_COPY, E_UB_EARLY, E_N };
typedef int (*rule_fn)(int keeps, int early, int flush);
static int rule_0520(int k, int e, int f) { return bm_after_end(k, e, f); }
static int rule_0518(int k, int e, int f) { (void)e; (void)f; return k; }
static int rule_keep_early_always(int k, int e, int f) { return e ? 1 : bm_after_end(k, e, f); }
static int rule_keep_all(int k, int e, int f) { (void)k; (void)e; (void)f; return 1; }

static uint64_t rs = 0x2545F4914F6CDD1Dull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)rs; }

typedef struct { int clean, dirty, in_pass, pending; long merges, violations, ends; } st;
static void full_barrier(st *s) { s->clean = 1; s->dirty = 0; }
static void outside_write(st *s) { s->dirty = 1; }
static int open_ok = 1;   // flushes may end without their closing barrier
static int flush(st *s) {   // ubov_flush
    if (!s->pending) return UBF_NONE;
    s->pending = 0;
    if (!open_ok || rnd() % 8) { full_barrier(s); /* copies */ s->dirty = 1; full_barrier(s); return UBF_TAIL; }
    outside_write(s);   // none in a pool: only other work (as strict as can be: a write with no barrier after it)
    return UBF_OPEN;
}
static void pass_end(st *s, int why, rule_fn rule) {
    if (s->in_pass) s->ends++;
    s->in_pass = 0;
    int fl = flush(s);
    int keeps = why == E_SET_RT || why == E_BARRIER;
    if (!rule(keeps, why == E_UB_EARLY, fl)) s->clean = 0;
}
static void run(rule_fn rule, long steps, st *s, uint64_t seed) {
    rs = seed;
    *s = (st){0};
    for (long i = 0; i < steps; i++) {
        switch (rnd() % 9) {
        case 0: case 1: case 2: s->in_pass = 1; break;   // a draw
        case 3:   // a game barrier
            if (s->in_pass && s->clean) { if (s->dirty) s->violations++; s->merges++; }
            else { pass_end(s, E_BARRIER, rule); full_barrier(s); }
            break;
        case 4:   // a uniform update: kept, or the old way
            if (rnd() % 6) s->pending = 1;
            else { pass_end(s, E_UPDATE, rule); full_barrier(s); outside_write(s); full_barrier(s); }
            break;
        case 5: if (s->pending) { pass_end(s, E_UB_EARLY, rule); s->in_pass = 1; } break;   // a draw reading pending bytes
        case 6: if (rnd() % 2) { pass_end(s, E_DISPATCH, rule); outside_write(s); } else { pass_end(s, E_COPY, rule); outside_write(s); } break;
        case 7: pass_end(s, E_SET_RT, rule); break;
        case 8: if (rnd() % 64 == 0) { pass_end(s, E_SET_RT, rule); s->clean = 0; s->dirty = 0; } break;   // a new command buffer
        }
    }
}
int main(void) {
    int fails = 0;
    // the rule itself
    if (bm_after_end(0, 1, UBF_TAIL) != 1 || bm_after_end(0, 1, UBF_NONE) != 1 || bm_after_end(0, 1, UBF_OPEN) != 0 ||
        bm_after_end(1, 0, UBF_TAIL) != 1 || bm_after_end(1, 0, UBF_OPEN) != 0 || bm_after_end(0, 0, UBF_TAIL) != 0 ||
        bm_after_end(0, 0, UBF_NONE) != 0) { fprintf(stderr, "bm_after_end table\n"); fails++; }
    st a, b, c, d;
    long ma = 0, mb = 0, va = 0, vb = 0, vc = 0, vd = 0;
    for (int r = 0; r < 200; r++) {
        uint64_t seed = 0x9E3779B97F4A7C15ull * (uint64_t)(r + 1);
        run(rule_0520, 20000, &a, seed); run(rule_0518, 20000, &b, seed);
        run(rule_keep_early_always, 20000, &c, seed); run(rule_keep_all, 20000, &d, seed);
        ma += a.merges; mb += b.merges; va += a.violations; vb += b.violations; vc += c.violations; vd += d.violations;
    }
    if (va) { fprintf(stderr, "vkb_bmerge.h rule: %ld merges over an unsynchronised write\n", va); fails++; }
    // build 13's rule kept the state after a target change whatever the copies recorded: unsafe in this strict model
    // only when a flush ends without its closing barrier (in the backend that work, mirror and pool copies, brings its own
    // barriers); with every flush closed it is safe
    long vb_closed = 0;
    open_ok = 0;
    for (int r = 0; r < 200; r++) { run(rule_0518, 20000, &b, 0x9E3779B97F4A7C15ull * (uint64_t)(r + 1)); vb_closed += b.violations; }
    open_ok = 1;
    if (vb_closed) { fprintf(stderr, "build 13 rule with closed flushes: %ld unsafe merges\n", vb_closed); fails++; }
    if (!vc) { fprintf(stderr, "keeping the state after every early end (also without the closing barrier) was not caught\n"); fails++; }
    if (!vd) { fprintf(stderr, "keeping the state after every end was not caught\n"); fails++; }
    if (ma <= mb) { fprintf(stderr, "no more merges than build 13's rule (%ld vs %ld)\n", ma, mb); fails++; }
    printf("test_bmerge: merges %ld (build 13 rule %ld), unsafe merges 0520 %ld / build 13 %ld (strict model; %ld with closed flushes); wrong rules caught: early-always %ld, keep-all %ld; %s\n",
           ma, mb, va, vb, vb_closed, vc, vd, fails ? "FAILED" : "all ok");
    return fails != 0;
}
