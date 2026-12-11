// [UIT 0538] Test of vkb_pool_tcache.h's side-by-side keys and last-entry shortcut (TOTK_VK_POOL_LAST) against the
// code before 0538 (copied below, renamed old_*): the same sequences of entries put and looked up, with pools nested,
// overlapping, adjacent and apart, several submissions and table generations, ranges of 0 bytes and at the top of the
// address space. Every lookup must give the same entry (or none) as the old search, with the shortcut off and on.
//  1. randomized equivalence (2 million lookups); 2. the shortcut is used only while no two entries overlap;
//  3. speed of a synthetic draw pattern (~20 lookups a draw over a few pools): old search, new search, with the shortcut
// cc -O2 -Isrc/gfx tools/tests/test_pool_tcache_last.c -o /tmp/t && /tmp/t
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../src/gfx/vkb_pool_tcache.h"
// ---- vkb_pool_tcache.h before UIT 0538 (the read entries' part), renamed
#define old_PTC_R 8
#define old_PTC_W 16
typedef struct { uint64_t lo, hi, sub, gen, base, soff; void *sbuf; int copy, ns; } old_ptc_read;   // copy: sbuf/soff hold the current copy; ns: never copied
typedef struct { uint64_t lo, hi, sub, gen; } old_ptc_write;
typedef struct { old_ptc_read r[old_PTC_R]; old_ptc_write w[old_PTC_W]; unsigned nr, nw; uint64_t hits, misses; } old_ptc_t;

static inline const old_ptc_read *old_ptc_find(const old_ptc_t *c, uint64_t addr, uint64_t len, uint64_t sub, uint64_t gen) {
    for (int i = 0; i < old_PTC_R; i++) {
        const old_ptc_read *e = &c->r[i];
        if (e->sub == sub && e->gen == gen && addr >= e->lo && addr + len <= e->hi && addr + len >= addr) return e;
    }
    return 0;
}
static inline void old_ptc_put(old_ptc_t *c, const old_ptc_read *e) {
    for (int i = 0; i < old_PTC_R; i++)   // the same pool again (another submission): its slot
        if (c->r[i].lo == e->lo && c->r[i].hi == e->hi) { c->r[i] = *e; return; }
    c->r[c->nr++ % old_PTC_R] = *e;
}
static inline int old_ptc_wfind(const old_ptc_t *c, uint64_t addr, uint64_t len, uint64_t sub, uint64_t gen) {
    for (int i = 0; i < old_PTC_W; i++) {
        const old_ptc_write *e = &c->w[i];
        if (e->sub == sub && e->gen == gen && addr >= e->lo && addr + len <= e->hi && addr + len >= addr) return 1;
    }
    return 0;
}
static inline void old_ptc_wput(old_ptc_t *c, uint64_t addr, uint64_t len, uint64_t sub, uint64_t gen) {
    c->w[c->nw++ % old_PTC_W] = (old_ptc_write){addr, addr + len, sub, gen};
}
// ----
static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)
static uint64_t rs = 0x243f6a8885a308d3ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
enum { NPOOL = 10 };
static uint64_t plo[NPOOL], phi[NPOOL];
static void make_pools(int overlap) {   // overlap 0: apart and adjacent only; 1: some nested and overlapping too
    uint64_t at = 0x80000000ull;
    for (int i = 0; i < NPOOL; i++) {
        uint64_t sz = (1 + rnd() % 64) << 12;
        if (overlap && i && rnd() % 3 == 0) { int j = (int)(rnd() % i); plo[i] = plo[j] + (rnd() % 4) * 4096; phi[i] = plo[i] + sz; continue; }
        if (rnd() % 2) at += (rnd() % 8) << 12;   // apart, else adjacent
        plo[i] = at; phi[i] = at + sz; at += sz;
    }
    if (rnd() % 4 == 0) { plo[NPOOL - 1] = UINT64_MAX - 0x3fff; phi[NPOOL - 1] = UINT64_MAX; }   // at the top
}
static int same(const old_ptc_read *o, const old_ptc_t *oc, const ptc_read *n, const ptc_t *nc) {
    if (!o || !n) return !o && !n;
    return (o - oc->r) == (n - nc->r) && o->lo == n->lo && o->hi == n->hi && o->sub == n->sub && o->gen == n->gen && o->base == n->base;
}
int main(int argc, char **argv) {
    int quick = argc > 1;
    uint64_t looks = 0, fast = 0, fast_ovl = 0, mutant_diff = 0;
    int lastp = 0;
    for (int round = 0; round < (quick ? 200 : 2000); round++) {
        make_pools(round % 2);
        old_ptc_t oc; ptc_t nc;
        memset(&oc, 0, sizeof oc); memset(&nc, 0, sizeof nc);
        uint64_t sub = 1 + rnd() % 3, gen = rnd() % 3;
        for (int step = 0; step < 1000; step++) {
            uint64_t r = rnd() % 100;
            if (r < 1) sub++;
            else if (r < 2) gen++;
            else if (r < 25) {
                int i = (int)(rnd() % NPOOL);
                uint64_t s = rnd() % 4 == 0 ? sub - 1 : sub, g = rnd() % 4 == 0 ? gen - 1 : gen;   // some stale
                old_ptc_read oe = {plo[i], phi[i], s, g, plo[i], rnd(), (void *)(uintptr_t)rnd(), (int)(rnd() % 2), (int)(rnd() % 2)};
                ptc_read ne = {oe.lo, oe.hi, oe.sub, oe.gen, oe.base, oe.soff, oe.sbuf, oe.copy, oe.ns};
                old_ptc_put(&oc, &oe); ptc_put(&nc, &ne);
            } else {
                int i = rnd() % 2 ? lastp : (int)(rnd() % NPOOL);   // lookups repeat a pool, as a draw's do
                lastp = i;
                uint64_t span = phi[i] - plo[i], a = plo[i] + (span ? rnd() % span : 0), len;
                switch (rnd() % 6) {
                case 0: len = 0; break;
                case 1: len = phi[i] - a; break;
                case 2: len = phi[i] - a + 1 + rnd() % 8192; break;   // past the pool's end
                case 3: a = plo[i] - 1 - rnd() % 4096; len = 1 + rnd() % 8192; break;   // before it
                case 4: len = UINT64_MAX - a + 1 + rnd() % 16; break;   // wraps
                default: len = 1 + (phi[i] - a > 1 ? rnd() % (phi[i] - a) : 0);
                }
                uint64_t s = rnd() % 8 == 0 ? sub + 1 : sub;
                const old_ptc_read *o = old_ptc_find(&oc, a, len, s, gen);
                CHECK(same(o, &oc, ptc_find(&nc, a, len, s, gen), &nc), "round %d step %d: the search differs", round, step);
                int f = 0;
                ptc_t before = nc;   // (for the check below: the shortcut's last entry as of this lookup)
                const ptc_read *n = ptc_find_last(&nc, a, len, s, gen, 1, &f);
                CHECK(same(o, &oc, n, &nc), "round %d step %d: the shortcut differs (fast %d, overlap %d)", round, step, f, nc.ovl);
                looks++; fast += f; if (f && nc.ovl) fast_ovl++;
                if (nc.ovl) {   // the check can tell: the shortcut without the overlap rule (a copy) gives other entries
                    ptc_t m = before; m.ovl = 0;
                    if (!same(o, &oc, ptc_find_last(&m, a, len, s, gen, 1, &f), &m)) mutant_diff++;
                }
            }
        }
    }
    CHECK(fast > 0, "the shortcut never answered");
    CHECK(fast_ovl == 0, "the shortcut answered while entries overlapped");
    CHECK(mutant_diff > 0, "the shortcut without the overlap rule was never found wrong (the test cannot tell)");
    printf("equivalence: %llu lookups, the same entry as the old search every time; %llu (%.0f%%) answered by the shortcut; "
           "without the overlap rule %llu would have differed\n",
           (unsigned long long)looks, (unsigned long long)fast, 100.0 * (double)fast / (double)looks, (unsigned long long)mutant_diff);
    {   // 3. speed (synthetic): 8 pools current, draws of ~20 lookups each over 3-6 of them, consecutive lookups repeating a pool
        make_pools(0);
        old_ptc_t oc; ptc_t nc; memset(&oc, 0, sizeof oc); memset(&nc, 0, sizeof nc);
        for (int i = 0; i < 8; i++) {
            old_ptc_read oe = {plo[i], phi[i], 9, 3, plo[i], 0, (void *)1, 1, 0};
            ptc_read ne = {plo[i], phi[i], 9, 3, plo[i], 0, (void *)1, 1, 0};
            old_ptc_put(&oc, &oe); ptc_put(&nc, &ne);
        }
        enum { N = 1 << 16 };
        static uint64_t qa[N], ql[N];
        int cur = 0;
        for (int k = 0; k < N; k++) {
            if (rnd() % 4 == 0) cur = (int)(rnd() % 8);   // a run of lookups in one pool (a draw's constants), then another
            uint64_t span = phi[cur] - plo[cur];
            qa[k] = plo[cur] + (rnd() % (span / 256)) * 256; ql[k] = 256;
        }
        int reps = quick ? 50 : 500;
        volatile uintptr_t sink = 0;
        double t0 = now();
        for (int r = 0; r < reps; r++) for (int k = 0; k < N; k++) sink += (uintptr_t)old_ptc_find(&oc, qa[k], ql[k], 9, 3);
        double t1 = now();
        for (int r = 0; r < reps; r++) for (int k = 0; k < N; k++) sink += (uintptr_t)ptc_find(&nc, qa[k], ql[k], 9, 3);
        double t2 = now();
        uint64_t fh = 0;
        for (int r = 0; r < reps; r++) for (int k = 0; k < N; k++) { int f; sink += (uintptr_t)ptc_find_last(&nc, qa[k], ql[k], 9, 3, 1, &f); fh += f; }
        double t3 = now();
        double n = (double)reps * N;
        printf("speed (synthetic draw pattern, one thread): old search %.2f ns a lookup, side-by-side keys %.2f ns, with the last-entry shortcut %.2f ns (%.0f%% by the shortcut)\n",
               (t1 - t0) / n * 1e9, (t2 - t1) / n * 1e9, (t3 - t2) / n * 1e9, 100.0 * (double)fh / n);
    }
    printf(fails ? "FAILED (%d)\n" : "all passed\n", fails);
    return fails != 0;
}
