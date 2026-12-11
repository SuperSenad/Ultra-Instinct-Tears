// [UIT 0467] Box test of TOTK_VK_PASS_PARTS (src/gfx/vkb_passcut.h) against the current default (stream + ramp,
// src/gfx/vkb_chunk_ramp.h, vkb_early.h).
//  1. parsing and the cut rule: off is exactly the old rule; on cuts at pass ends from 32 / 120 draws, inside a pass
//     only at 512 (or a smaller split), never past the table, the old rule again from 3/4 of the table.
//  2. a model of one Lookout Landing submission (shapes from the 2026-10-31 logs: 6,273 draws, ~246 passes, walk
//     0.8 ms, prologue 1.2 ms, 8.6 us a draw in the first 1,200 draws and 3.8 after, 6 recording threads + the
//     translation thread, GPU 11 ms) with the costs the plain ramp model leaves out: a chunk's own CPU set-up (30 us),
//     its barrier on the GPU (15 us), a pass restart when a chunk begins inside a pass (40 us of GPU), and one
//     vkQueueSubmit2 per part on the single submit thread (60 us each, in order). Three frame shapes: random passes,
//     a frame with a few long passes first (shadow cascades, the G-buffer), and even draw costs.
// The default is chosen from this: on only if it finishes the GPU sooner in every shape. A model, not the game.
// cc -O2 -Wall -Werror -Isrc/gfx tools/tests/test_pass_cuts.c -o /tmp/t && /tmp/t
#include "vkb_chunk_ramp.h"
#include "vkb_early.h"
#include "vkb_passcut.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
enum { MT_MAXCH = 96, NDRAW = 6273, NTHR = 7, NOPS = NDRAW + 400 };

static unsigned char is_rt[NOPS];
static double cost_us[NOPS];
static int nops;
enum { SHAPE_RANDOM, SHAPE_LONG, SHAPE_EVEN };
static void make_frame(int shape) {
    unsigned s = 4242;
    nops = 0;
    int draws = 0, in_pass = 0;
    // SHAPE_LONG: 4 shadow passes of 300 draws, a G-buffer pass of 2,000, then small passes (about 20 draws)
    static const int long_pass[] = {300, 300, 300, 300, 2000};
    int lp = 0;
    while (draws < NDRAW) {
        s = s * 1103515245u + 12345u;
        int end;
        if (shape == SHAPE_LONG && lp < 5) { end = in_pass >= long_pass[lp]; if (end) lp++; }
        else end = in_pass && (s >> 16) % (shape == SHAPE_LONG ? 20 : 26) == 0;
        if (nops && end) { is_rt[nops++] = 1; in_pass = 0; continue; }
        double c = shape == SHAPE_EVEN ? 4.6 : draws < 1200 ? 8.6 : 3.8;
        cost_us[nops] = c * (0.5 + ((s >> 8) & 255) / 255.0);
        is_rt[nops++] = 0;
        draws++; in_pass++;
    }
}
// the walk: chunk k starts at op start[k]; mid[k]: it begins inside a pass (a restart on the GPU)
static int cut(int on, int split, int ramp, int *start, int *draws, unsigned char *mid) {
    int nch = 0, d = 0;
    start[0] = 0; mid[0] = 0;
    for (int i = 0; i < nops; i++) {
        uint64_t lim = vkb_chunk_limit(nch, split, ramp);
        if (vkb_pc_cut(nch, MT_MAXCH, is_rt[i], !is_rt[i], (uint64_t)d, on, split, lim)) {
            draws[nch++] = d; start[nch] = i; mid[nch] = !is_rt[i]; d = 0;
        }
        if (!is_rt[i]) d++;
    }
    draws[nch++] = d;
    return nch;
}
typedef struct { double first, done; int chunks, parts, restarts; } result;
static result model(int on, int split, int ramp) {
    static int start[MT_MAXCH + 1], dr[MT_MAXCH];
    static unsigned char mid[MT_MAXCH + 1];
    int nch = cut(on, split, ramp, start, dr, mid);
    start[nch] = nops;
    const double pro = 1.2, walk = 0.8, gpu_total = 11.0, chunk_cpu = 0.030, glue = 0.015, restart = 0.040, submit = 0.060;
    double rec[MT_MAXCH], cutt[MT_MAXCH], fin[MT_MAXCH], gpu[MT_MAXCH];
    result r = {0, 0, nch, 0, 0};
    for (int k = 0; k < nch; k++) {
        rec[k] = chunk_cpu;
        for (int i = start[k]; i < start[k + 1]; i++) if (!is_rt[i]) rec[k] += cost_us[i] / 1000.0;
        cutt[k] = pro + walk * (double)start[k + 1] / nops;
        gpu[k] = gpu_total * dr[k] / NDRAW + glue + (mid[k] ? restart : 0);
        r.restarts += mid[k];
    }
    double free_at[NTHR];
    for (int t = 0; t < NTHR; t++) free_at[t] = t == 0 ? pro + walk : pro;
    for (int k = 0; k < nch; k++) {
        int b = 0;
        for (int t = 1; t < NTHR; t++) if (free_at[t] < free_at[b]) b = t;
        double s = free_at[b] > cutt[k] ? free_at[b] : cutt[k];
        fin[k] = s + rec[k];
        free_at[b] = fin[k];
    }
    int parts = vkb_pc_parts(on, 1, vkb_ramp_parts(VKB_EARLY_STREAM_MAX, 1, on ? 0 : ramp));
    double ev[MT_MAXCH + 1], gpu_free = 0, sub_free = 0;
    int nev = 0, next = 0, sent = 0;
    unsigned char done[MT_MAXCH];
    uint64_t d64[MT_MAXCH];
    for (int k = 0; k < nch; k++) { ev[nev++] = fin[k]; d64[k] = (uint64_t)dr[k]; }
    ev[nev++] = pro + walk;
    for (int i = 1; i < nev; i++) for (int j = i; j > 0 && ev[j] < ev[j - 1]; j--) { double t = ev[j]; ev[j] = ev[j - 1]; ev[j - 1] = t; }
    r.first = -1;
#define SEND(from, to, now) do { double s0 = sub_free > (now) ? sub_free : (now); sub_free = s0 + submit;            \
        for (int k = (from); k < (to); k++) { double s = gpu_free > sub_free ? gpu_free : sub_free;                  \
            if (r.first < 0) r.first = s; gpu_free = s + gpu[k]; } r.parts++; } while (0)
    for (int e = 0; e < nev; e++) {
        double now = ev[e];
        if (now < pro + walk) continue;
        for (int k = 0; k < nch; k++) done[k] = fin[k] <= now;
        int to = vkb_early_stream_plan(next, nch, done, d64, parts, sent, vkb_pc_min_draws(on, sent, VKB_EARLY_MIN_DRAWS));
        if (to > next) { SEND(next, to, now); next = to; sent++; }
    }
    double last = 0;
    for (int k = 0; k < nch; k++) if (fin[k] > last) last = fin[k];
    if (next < nch) SEND(next, nch, last);
#undef SEND
    r.done = gpu_free;
    return r;
}

int main(void) {
    CHECK(!vkb_pc_parse(NULL) && !vkb_pc_parse("") && !vkb_pc_parse("0") && !vkb_pc_parse("off") && !vkb_pc_parse("-"), "off values");
    CHECK(vkb_pc_parse("1") && vkb_pc_parse("on") && vkb_pc_parse("ON"), "on values");
    // off: the old rule exactly, for every chunk index, draw count and split
    int same = 1;
    for (int k = 0; k < MT_MAXCH; k++)
        for (uint64_t d = 0; d < 1300; d += 7)
            for (int rt = 0; rt < 2; rt++)
                for (int sp = 0; sp <= 600; sp += 300) {
                    uint64_t lim = vkb_chunk_limit(k, sp, 200);
                    int old = k < MT_MAXCH - 1 && ((rt && d >= 400) || (sp && !rt && d >= lim));
                    if (vkb_pc_cut(k, MT_MAXCH, rt, !rt, d, 0, sp, lim) != old) same = 0;
                }
    CHECK(same, "off differs from the old rule");
    CHECK(vkb_pc_cut(0, 96, 1, 0, 32, 1, 600, 200) && !vkb_pc_cut(0, 96, 1, 0, 31, 1, 600, 200), "first chunk at a pass end from 32");
    CHECK(vkb_pc_cut(3, 96, 1, 0, 120, 1, 600, 200) && !vkb_pc_cut(3, 96, 1, 0, 119, 1, 600, 200), "later chunks at a pass end from 120");
    CHECK(!vkb_pc_cut(9, 96, 0, 1, 511, 1, 600, 600) && vkb_pc_cut(9, 96, 0, 1, 512, 1, 600, 600), "inside a pass at 512 at most");
    CHECK(!vkb_pc_cut(3, 96, 0, 1, 199, 1, 600, 200) && vkb_pc_cut(3, 96, 0, 1, 200, 1, 600, 200), "inside a pass: the ramp's smaller limit");
    CHECK(vkb_pc_cut(9, 96, 0, 1, 300, 1, 300, 300) && !vkb_pc_cut(3, 96, 0, 1, 5000, 1, 0, 0), "a smaller split wins; split 0 never inside");
    CHECK(!vkb_pc_cut(72, 96, 1, 0, 200, 1, 600, 600) && vkb_pc_cut(72, 96, 1, 0, 400, 1, 600, 600), "the old rule from 3/4 of the table");
    CHECK(!vkb_pc_cut(95, 96, 1, 0, 5000, 1, 600, 600), "never past the table");
    CHECK(vkb_pc_min_draws(1, 0, 200) == 32 && vkb_pc_min_draws(1, 1, 200) == 120 && vkb_pc_min_draws(0, 0, 200) == 200, "part sizes");
    CHECK(vkb_pc_parts(1, 1, 14) == 24 && vkb_pc_parts(1, 0, 3) == 3 && vkb_pc_parts(0, 1, 14) == 14 && vkb_pc_parts(1, 1, 1) == 1, "part caps");
    static const char *const names[] = {"random passes", "long passes first", "even draw costs"};
    int better = 1;
    for (int sh = 0; sh < 3; sh++) {
        make_frame(sh);
        static int st[MT_MAXCH + 1], dr[MT_MAXCH];
        static unsigned char mid[MT_MAXCH + 1];
        int n = cut(1, 600, 200, st, dr, mid), sum = 0;
        for (int k = 0; k < n; k++) sum += dr[k];
        CHECK(sum == NDRAW && n <= MT_MAXCH, "%s: every draw in one chunk (%d, %d chunks)", names[sh], sum, n);
        result a = model(0, 600, 0), b = model(0, 600, 200), c = model(1, 600, 200);
        printf("model, %s:\n", names[sh]);
        printf("  stream only:      %2d chunks, %2d restarts, %2d parts, GPU starts %.2f ms, done %.2f ms\n", a.chunks, a.restarts, a.parts, a.first, a.done);
        printf("  stream + ramp:    %2d chunks, %2d restarts, %2d parts, GPU starts %.2f ms, done %.2f ms (the current default)\n", b.chunks, b.restarts, b.parts, b.first, b.done);
        printf("  pass-end parts:   %2d chunks, %2d restarts, %2d parts, GPU starts %.2f ms, done %.2f ms (%+.2f ms against the default)\n", c.chunks, c.restarts, c.parts, c.first, c.done, c.done - b.done);
        if (!(c.done < b.done - 0.2)) better = 0;
    }
    printf("default: %s\n", better ? "on (sooner in every shape)" : "off (not sooner in every shape of the model)");
    printf(fails ? "FAIL (%d)\n" : "ok\n", fails);
    return fails != 0;
}
