// [UIT 0535 / 0536] Model of the translation thread's "write-watch scans" layer (backend_vk.c sync_gather at a
// submission's start, after the 0249 prescan): the looks (nvn_dirty_runs_stamp of src/gfx/nvn/nvn_dirty_win.c), their
// page pass and the run copies taken on the CPU (run_put_gm with snapshots: a memcpy per run), with the 64 KiB gap and
// with TOTK_VK_POOL_GAP_SNAP's gap 0 (src/gfx/vkb_shadow_gap.h).
//  1. correctness: with gap 0 every written page is copied, and only written pages; with 64 KiB the written pages are
//     a subset of what is copied (the 0029 rule unchanged: pending GPU writes give gap 0 either way).
//  2. the cost counters (nvn_dirty_cost_stats): a look after the prescan makes no write-watch call of its own.
//  3. timing: 466 pools, ~417 MiB (a test build 19 log at its heaviest: 466 pools brought up to date, 417 MiB of pool
//     copies), the written pages in clusters; bytes and time with both gaps. The write watch is a fake here (its
//     system call cost is not modelled: the prescan's in-game time is in the 0249 log line).
// cc -O2 -pthread -Wall -Werror -Isrc/gfx/nvn -Isrc/gfx tools/tests/test_ww_cost.c -o /tmp/t && /tmp/t
#include "../../src/gfx/nvn/nvn_dirty_win.c"
#include "../../src/gfx/vkb_shadow_gap.h"
#include <stdio.h>
#include <sys/mman.h>

#define MAXW (1 << 20)
static uint64_t *w_pages; static int w_n;
int plat_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, int max, uint64_t *page) {   // pages marked since the last call, once
    *page = 4096;
    int n = 0, k = 0;
    for (int i = 0; i < w_n; i++) {
        if (w_pages[i] >= addr && w_pages[i] < addr + size) { if (n < max) pages[n++] = w_pages[i]; }
        else w_pages[k++] = w_pages[i];
    }
    w_n = k;
    return n;
}
static uint64_t tnow(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static uint64_t rs = 88172645463325252ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)

enum { NP = 466 };
static uint8_t *mem; static size_t plen[NP], poff[NP], total;
static uint8_t *ring; static size_t ring_n, ring_cap;
static uint8_t *want_pg;   // test 1: pages written in this round (by page index of mem)
static uint64_t copied, copied_unwritten, copied_missing;
static int no_copy;   // timing: the page pass alone (the run callbacks copy nothing)
typedef struct { int i; int check; } ctx_t;
static void run_cb(void *c_, size_t off, size_t n) {   // run_put_gm with a snapshot: a memcpy from game memory
    ctx_t *c = c_;
    uint8_t *src = mem + poff[c->i] + off;
    if (ring_n + n > ring_cap) ring_n = 0;
    if (!no_copy) memcpy(ring + ring_n, src, n);
    ring_n += n;
    copied += n;
    if (c->check) for (size_t q = 0; q < n; q += 4096) { size_t pg = (poff[c->i] + off + q) / 4096; if (!want_pg[pg]) copied_unwritten += 4096; else want_pg[pg] = 2; }
}
static void mark(size_t pg) { w_pages[w_n++] = (uint64_t)(uintptr_t)(mem + pg * 4096); mem[pg * 4096] ^= 1; if (want_pg) want_pg[pg] = 1; }
// clusters of 1-4 written pages, 4-48 KiB apart, in some pools
static void write_round(int npools, int clusters) {
    for (int k = 0; k < npools; k++) {
        int i = (int)(rnd() % NP);
        size_t pages = plen[i] / 4096, at = rnd() % pages;
        for (int c = 0; c < clusters && at < pages; c++) {
            int run = 1 + (int)(rnd() % 4);
            for (int j = 0; j < run && at < pages; j++, at++) if (w_n < MAXW) mark(poff[i] / 4096 + at);
            at += 1 + rnd() % 12;
        }
    }
}
static uint64_t st[NP];
static void looks(size_t gap, int check) {
    for (int i = 0; i < NP; i++) {
        ctx_t c = {i, check}; uint64_t now = 0;
        nvn_dirty_runs_stamp(mem + poff[i], plen[i], st[i], gap, run_cb, &c, &now);
        st[i] = now;
    }
}
static void prescan(void) {   // 0249: the epoch's whole-range scans first (here on this thread), then the looks
    nvn_dirty_epoch_begin();
    uint64_t e = nvn_dirty_epoch_now();
    for (int i = 0; i < NP; i++) nvn_dirty_epoch_prescan(mem + poff[i], e);
}

int main(int argc, char **argv) {
    int quick = argc > 1;
    g_watch = 1;
    w_pages = malloc(sizeof *w_pages * MAXW);
    for (int i = 0; i < NP; i++) { int sh = 4 + (int)(rnd() % 9); plen[i] = ((size_t)1 << sh) * 4096 * 3 / 2; plen[i] &= ~(size_t)4095; total += plen[i]; }
    // scale to ~417 MiB
    double sc = (417.0 * 1048576.0) / (double)total; total = 0;
    for (int i = 0; i < NP; i++) { plen[i] = ((size_t)(plen[i] * sc) + 4095) & ~(size_t)4095; if (plen[i] < 4096) plen[i] = 4096; poff[i] = total; total += plen[i] + (1 << 20); }
    mem = mmap((void *)0x0800000000ull, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mem == MAP_FAILED) { printf("no memory for the model\n"); return 1; }
    memset(mem, 7, total);
    ring_cap = 64u << 20; ring = malloc(ring_cap); memset(ring, 0, ring_cap);
    for (int i = 0; i < NP; i++) nvn_dirty_add_range(mem + poff[i], plen[i]);
    prescan(); looks(65536, 0);   // the first copies (every page: new pools count as written)
    // 1. correctness of the gaps
    want_pg = calloc(total / 4096, 1);
    for (int gi = 0; gi < 2; gi++) {
        size_t gap = vkb_shadow_gap_snap(0, 0, 1, gi);
        memset(want_pg, 0, total / 4096);
        copied = copied_unwritten = 0;
        write_round(60, 6);
        prescan(); looks(gap, 1);
        copied_missing = 0; for (size_t q = 0; q < total / 4096; q++) if (want_pg[q] == 1) copied_missing++;
        CHECK(copied_missing == 0, "gap %zu: %llu written pages not copied", gap, (unsigned long long)copied_missing);
        if (!gap) CHECK(copied_unwritten == 0, "gap 0 copied %llu unwritten bytes", (unsigned long long)copied_unwritten);
        else CHECK(copied_unwritten > 0, "the 64 KiB gap copied no unwritten page (the model has no gaps)");
    }
    CHECK(vkb_shadow_gap_snap(1, 0, 0, 0) == 0 && vkb_shadow_gap_snap(0, 0, 0, 1) == 65536 && vkb_shadow_gap_snap(1, 1, 0, 0) == 65536, "the 0029 rule changed");
    free(want_pg); want_pg = NULL;
    // 2. a look after the prescan makes no write-watch call itself
    {
        uint64_t a[6], b[6];
        write_round(30, 4);
        prescan();
        nvn_dirty_cost_stats(a);
        looks(65536, 0);
        nvn_dirty_cost_stats(b);
        CHECK(b[2] == a[2], "looks after the prescan made %llu write-watch calls", (unsigned long long)(b[2] - a[2]));
        CHECK(b[5] > a[5], "the page pass found no written page");
        nvn_dirty_epoch_begin();   // a look in a new epoch without the prescan scans itself
        nvn_dirty_cost_stats(a);
        looks(65536, 0);
        nvn_dirty_cost_stats(b);
        CHECK(b[2] - a[2] == NP, "a look without the prescan: %llu calls of its own, not %d", (unsigned long long)(b[2] - a[2]), NP);
    }
    // 3. timing
    int rounds = quick ? 20 : 200;
    struct { int pools, clusters; const char *what; } pat[] = {{140, 6, "140 pools written, 6 clusters each"}, {40, 30, "40 pools written, 30 clusters each"}};
    for (unsigned k = 0; k < sizeof pat / sizeof pat[0]; k++) {
        double ms[2], mib[2], pass[2];
        for (int gi = 0; gi < 2; gi++) {
            size_t gap = vkb_shadow_gap_snap(0, 0, 1, gi);
            uint64_t t = 0, by = 0, pn = 0;
            rs = 1234567 + k;
            for (int r = 0; r < rounds; r++) {
                write_round(pat[k].pools, pat[k].clusters);
                prescan();
                uint64_t a[6], b[6]; nvn_dirty_cost_stats(a);
                copied = 0;
                uint64_t t0 = tnow();
                looks(gap, 0);
                t += tnow() - t0; by += copied;
                nvn_dirty_cost_stats(b); pn += b[4] - a[4];
            }
            ms[gi] = t / 1e6 / rounds; mib[gi] = by / 1048576.0 / rounds; pass[gi] = pn / 1e6 / rounds;
        }
        {   // the page pass alone, same pattern
            uint64_t t = 0; rs = 1234567 + k; no_copy = 1;
            for (int r = 0; r < rounds; r++) { write_round(pat[k].pools, pat[k].clusters); prescan(); uint64_t t0 = tnow(); looks(65536, 0); t += tnow() - t0; }
            no_copy = 0;
            printf("timing (%s): the looks without the copies (page pass, locks, lookups) %.3f ms\n", pat[k].what, t / 1e6 / rounds);
        }
        printf("timing (%s): the looks of %d pools %.3f ms, %.2f MiB copied with the 64 KiB gap; %.3f ms, %.2f MiB with TOTK_VK_POOL_GAP_SNAP=1 "
               "(page pass with copies by the counters %.3f / %.3f ms; synthetic, host memory)\n", pat[k].what, NP, ms[0], mib[0], ms[1], mib[1], pass[0], pass[1]);
        CHECK(mib[1] <= mib[0], "gap 0 copied more");
    }
    printf(fails ? "FAILED (%d)\n" : "all passed\n", fails);
    return fails != 0;
}
