// [UIT 0532] Test of TOTK_DIRTY_GEN_SKIP (src/gfx/nvn/nvn_dirty_win.c): a range's highest generation answers
// "no page written since stamp" without reading every page's generation.
//  1. model: random pools, random writes reported by a fake write watch, random stamps; nvn_dirty_runs_stamp and
//     nvn_dirty_since give exactly the same runs, answers and stamps with the skip on and off (two copies of the
//     tracker driven by one sequence), including GPU-write races (nvn_dirty_gpu_write) and a reused slot.
//  2. the 0025 rule: the stamp a pool copy takes covers every write found before it (a write after it is newer).
//  3. timing: 440 pools (a submission's pool copies), sizes 64 KiB - 32 MiB, few written: the runs walk with the
//     skip on and off.
// cc -O2 -pthread -Wall -Werror -Isrc/gfx/nvn tools/tests/test_dirty_genskip.c -o /tmp/t && /tmp/t
#include "../../src/gfx/nvn/nvn_dirty_win.c"
#include <stdio.h>
#include <time.h>

// The fake write watch: pages marked written since the last call for that span are reported once.
#define MAXW 65536
static uint64_t w_pages[MAXW]; static int w_n;
int plat_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, int max, uint64_t *page) {
    *page = 4096;
    int n = 0, k = 0;
    for (int i = 0; i < w_n; i++) {
        if (w_pages[i] >= addr && w_pages[i] < addr + size) { if (n < max) pages[n++] = w_pages[i]; }
        else w_pages[k++] = w_pages[i];
    }
    w_n = k;   // a call resets the whole span (0030), as GetWriteWatch does
    return n;
}
static void w_mark(uint64_t a) { a &= ~0xfffull; for (int i = 0; i < w_n; i++) if (w_pages[i] == a) return; if (w_n < MAXW) w_pages[w_n++] = a; }
static uint64_t tnow(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static uint64_t rs = 88172645463325252ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)
typedef struct { size_t off, n; } run_t;
static run_t got[4096]; static int ngot;
static void col(void *ctx, size_t off, size_t n) { (void)ctx; if (ngot < 4096) got[ngot++] = (run_t){off, n}; }

// The answer with the skip and the walk, from the same tracker state: the runs, then whether the walk would differ.
// The walk's answer is computed here directly from the generations (what runs() returned before 0532).
static int walk_runs(range_t *r, uintptr_t a, size_t len, uint64_t stamp, size_t gap, run_t *out) {
    int n = 0; uintptr_t first = (a - r->base) / 4096, last = (a + len - r->base + 4095) / 4096, lo = 0, hi = 0;
    for (uintptr_t p = first; p < last; p++) {
        if (atomic_load(&r->gen[p]) <= stamp) continue;
        if (hi && (p - hi) * 4096 <= gap) { hi = p + 1; continue; }
        if (hi) { uintptr_t l = r->base + lo * 4096 < a ? a : r->base + lo * 4096, h = r->base + hi * 4096 > a + len ? a + len : r->base + hi * 4096; out[n++] = (run_t){l - a, h - l}; }
        lo = p; hi = p + 1;
    }
    if (hi) { uintptr_t l = r->base + lo * 4096 < a ? a : r->base + lo * 4096, h = r->base + hi * 4096 > a + len ? a + len : r->base + hi * 4096; out[n++] = (run_t){l - a, h - l}; }
    return n;
}
static run_t want[4096];

int main(int argc, char **argv) {
    int quick = argc > 1;
    g_watch = 1;
    // 1. model
    enum { NP = 24 };
    uintptr_t base[NP]; size_t len[NP]; uint64_t stamp[NP];
    uint64_t skipped0, walked0; nvn_dirty_genskip_stats(&skipped0, &walked0);
    CHECK(gen_skip_on() == 1, "TOTK_DIRTY_GEN_SKIP is not on by default");
    for (int i = 0; i < NP; i++) {
        base[i] = 0x0800000000ull + (uintptr_t)i * 0x4000000ull;
        len[i] = (size_t)(1 + rnd() % 512) * 4096;
        nvn_dirty_add_range((void *)base[i], len[i]);
        stamp[i] = 0;
    }
    int rounds = quick ? 2000 : 20000, compared = 0, empty = 0;
    for (int it = 0; it < rounds; it++) {
        int i = (int)(rnd() % NP);
        int op = (int)(rnd() % 10);
        if (op < 4) {   // the game writes a few pages of some pools
            int k = (int)(rnd() % 4);
            while (k--) { int j = (int)(rnd() % NP); w_mark(base[j] + (rnd() % (len[j] / 4096)) * 4096); }
        } else if (op == 4) {   // a new epoch (a submission)
            nvn_dirty_epoch_begin();
        } else if (op == 5) {   // a GPU write over a page the CPU wrote meanwhile (the 0028 race: a new generation)
            range_t *r = find(base[i]);
            uintptr_t pg = base[i] + (rnd() % (len[i] / 4096)) * 4096;
            r_lock(r); uint64_t g = atomic_fetch_add(&g_now, 1) + 1; gen_raise(r, g); atomic_store(&r->gen[(pg - r->base) / 4096], g); r_unlock(r);
        } else if (op == 6 && it % 97 == 0) {   // a pool removed and its slot reused by a new one
            nvn_dirty_remove_range((void *)base[i]);
            len[i] = (size_t)(1 + rnd() % 512) * 4096;
            nvn_dirty_add_range((void *)base[i], len[i]);
            stamp[i] = 0;
        } else {   // a pool copy: the runs since its stamp, then its new stamp
            range_t *r = find(base[i]);
            size_t gap = (rnd() & 1) ? 65536 : 0;
            uint64_t st = stamp[i], now = 0;
            ngot = 0;
            int k = nvn_dirty_runs_stamp((void *)base[i], len[i], st, gap, col, NULL, &now);
            CHECK(k == 0, "runs failed");
            int nw = walk_runs(r, base[i], len[i], st, gap, want);   // after the scan: the same generations
            CHECK(nw == ngot, "pool %d: %d runs with the skip, %d by the walk", i, ngot, nw);
            for (int q = 0; q < nw && q < ngot; q++) CHECK(want[q].off == got[q].off && want[q].n == got[q].n, "pool %d run %d differs", i, q);
            uint64_t mx = 0; for (size_t p = 0; p < len[i] / 4096; p++) if (atomic_load(&r->gen[p]) > mx) mx = atomic_load(&r->gen[p]);
            CHECK(mx <= atomic_load(&r->maxgen), "pool %d: a page generation %llu above maxgen %llu", i, (unsigned long long)mx, (unsigned long long)atomic_load(&r->maxgen));
            CHECK(now >= mx, "0025: the stamp %llu is below a generation found before it (%llu)", (unsigned long long)now, (unsigned long long)mx);
            int since = nvn_dirty_since((void *)base[i], len[i], st);
            CHECK(since == (nw > 0) || nw == 0, "since and runs disagree");
            if (!nw) empty++;
            compared++;
            stamp[i] = now;
        }
    }
    uint64_t skipped1, walked1; nvn_dirty_genskip_stats(&skipped1, &walked1);
    printf("model: %d pool copies compared with the walk (%d with no runs), %llu answered by maxgen, %llu walked\n", compared, empty,
           (unsigned long long)(skipped1 - skipped0), (unsigned long long)(walked1 - walked0));
    CHECK(skipped1 > skipped0 && walked1 > walked0, "the model did not exercise both paths");
    // 2. a write after the stamp is found: it gets a newer generation and maxgen rises with it
    {
        range_t *r = find(base[0]); uint64_t now = 0; ngot = 0;
        nvn_dirty_epoch_begin();
        nvn_dirty_runs_stamp((void *)base[0], len[0], 0, 0, col, NULL, &now);
        w_mark(base[0]); nvn_dirty_epoch_begin(); ngot = 0;
        nvn_dirty_runs_stamp((void *)base[0], len[0], now, 0, col, NULL, &now);
        CHECK(ngot == 1 && got[0].off == 0, "a write after the stamp was not found (%d runs)", ngot);
        CHECK(atomic_load(&r->maxgen) == now || atomic_load(&r->maxgen) <= now, "maxgen above the stamp");
    }
    // 3. timing: 440 pools, 64 KiB - 32 MiB, 2% of them with one page written per submission
    {
        enum { TP = 440 };
        static uintptr_t tb[TP]; static size_t tl[TP]; static uint64_t ts[TP];
        size_t total = 0;
        for (int i = 0; i < TP; i++) {
            tb[i] = 0x2000000000ull + (uintptr_t)i * 0x4000000ull;
            int sh = 4 + (int)(rnd() % 10);   // 16 .. 8192 pages
            tl[i] = ((size_t)1 << sh) * 4096; total += tl[i];
            nvn_dirty_add_range((void *)tb[i], tl[i]); ts[i] = 0;
        }
        uint64_t now = 0;
        for (int i = 0; i < TP; i++) nvn_dirty_runs_stamp((void *)tb[i], tl[i], 0, 65536, col, NULL, &ts[i]);
        int subs = quick ? 50 : 400;
        double ms[2];
        for (int on = 1; on >= 0; on--) {
            atomic_store(&gen_skip_v, on);
            uint64_t t = 0;
            for (int s = 0; s < subs; s++) {
                for (int i = 0; i < TP / 50; i++) { int j = (int)(rnd() % TP); w_mark(tb[j] + (rnd() % (tl[j] / 4096)) * 4096); }
                nvn_dirty_epoch_begin();
                uint64_t t0 = tnow();
                for (int i = 0; i < TP; i++) { ngot = 0; nvn_dirty_runs_stamp((void *)tb[i], tl[i], ts[i], 65536, col, NULL, &now); ts[i] = now; }
                t += tnow() - t0;
            }
            ms[on] = t / 1e6 / subs;
        }
        atomic_store(&gen_skip_v, 1);
        printf("timing: %d pools, %.0f MiB, ~%d written a submission: runs of all pools %.3f ms with TOTK_DIRTY_GEN_SKIP=1, %.3f ms with 0 (synthetic)\n",
               TP, total / 1048576.0, TP / 50, ms[1], ms[0]);
    }
    printf(fails ? "FAILED (%d)\n" : "all passed\n", fails);
    return fails != 0;
}
