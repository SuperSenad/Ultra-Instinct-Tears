// [UIT 0497] Box test: the several-frame pass profile's grouping and comparison (src/gfx/uit_passprof.h).
// cc -O2 -Isrc/gfx tools/tests/test_passprof.c -o /tmp/test_passprof && /tmp/test_passprof
#include <math.h>
#include <stdio.h>
#include "uit_passprof.h"
static int bad, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static int near(double a, double b) { return fabs(a - b) < 1e-9; }
static ppc_frame fr[9];
int main(void) {
    int n;
    CHECK(ppc_parse(NULL, &n) == 0 && n == 1);
    CHECK(ppc_parse("", &n) == 0);
    CHECK(ppc_parse("-", &n) == 0);
    CHECK(ppc_parse("6000", &n) == 6000 && n == 1);
    CHECK(ppc_parse("6000x27", &n) == 6000 && n == 27);
    CHECK(ppc_parse("6000X5", &n) == 6000 && n == 5);
    CHECK(ppc_parse("6000x999", &n) == 6000 && n == PPC_FRAMES_MAX);
    CHECK(ppc_parse("6000x0", &n) == 6000 && n == 1);
    CHECK(ppc_parse("0x5", &n) == 0);
    uint64_t a = ppc_key(3200, 1800, 0x34, 0, 1, "fs01"), b = ppc_key(3200, 1800, 0x34, 0, 1, "fs02"),
             c = ppc_key(1600, 900, 0x34, 0, 1, "fs01"), sh = ppc_key(2048, 2048, 0, 0x2a, 0, "");
    CHECK(a != b && a != c && b != c && a != sh);
    CHECK(a == ppc_key(3200, 1800, 0x34, 0, 1, "fs01"));
    CHECK(ppc_key(1, 1, 0, 0, 0, NULL) == ppc_key(1, 1, 0, 0, 0, ""));
    // nine frames: the same work, frame 4 also has 4 shadow passes (a periodic update) and a longer a
    for (int i = 0; i < 9; i++) {
        ppc_frame *f = &fr[i];
        f->frame = 100 + (uint64_t)i;
        ppc_add(f, a, 3.0 + 0.01 * i, 100, "scene");
        ppc_add(f, a, 1.0, 50, "scene");
        ppc_add(f, b, 2.0, 20, "post");
        ppc_add(f, c, 0.5, 5, "small");
        if (i == 4) { for (int k = 0; k < 4; k++) ppc_add(f, sh, 1.0, 300, "shadow"); ppc_add(f, a, 0.5, 10, "scene"); }
        f->span = f->inpass + 0.2;
    }
    CHECK(fr[0].passes == 4 && fr[0].ngroups == 3);
    CHECK(fr[4].passes == 9 && fr[4].ngroups == 4);
    const ppc_group *g = ppc_find(&fr[0], a);
    CHECK(g && g->passes == 2 && g->draws == 150 && near(g->ms, 4.0));
    CHECK(ppc_find(&fr[0], sh) == NULL);
    const ppc_frame *ptr[9];
    for (int i = 0; i < 9; i++) ptr[i] = &fr[i];
    int si = -1, mi = -1;
    CHECK(ppc_pick(ptr, 1, &si, &mi) == 0);
    CHECK(ppc_pick(ptr, 9, &si, &mi) == 1);
    CHECK(si == 4);
    CHECK(mi == 5);   // spans rise with i, frame 4 is the slowest: sorted 0 1 2 3 5 6 7 8 4, the middle one is frame 5
    ppc_delta d[8];
    int k = ppc_diff(&fr[4], &fr[mi], d, 8);
    CHECK(k == 2);
    CHECK(k >= 1 && d[0].slow->key == sh && near(d[0].delta, 4.0) && d[0].base_passes == 0);
    CHECK(k >= 2 && d[1].slow->key == a && d[1].delta > 0.4 && d[1].delta < 0.5);
    CHECK(ppc_diff(&fr[4], &fr[mi], d, 1) == 1 && d[0].slow->key == sh);
    CHECK(ppc_diff(&fr[0], &fr[0], d, 8) == 0);   // nothing longer than itself
    // more kinds than the table holds: the rest go to the last group, counted
    static ppc_frame big;
    for (int i = 0; i < PPC_GROUPS + 10; i++) ppc_add(&big, (uint64_t)i + 1, 1.0, 1, "x");
    CHECK(big.ngroups == PPC_GROUPS && big.passes == PPC_GROUPS + 10);
    CHECK(big.g[PPC_GROUPS - 1].passes == 11 && near(big.inpass, PPC_GROUPS + 10.0));
    // [UIT 0519] the longest gaps, their sum and counts, and the counts line
    {
        ppc_gap g[6] = {{0.10, 1, {2, 1, 0, 0, 0, 0}}, {0.50, 2, {4, 2, 1, 0, 0, 0}}, {0.05, 3, {1, 0, 0, 1, 0, 0}},
                        {0.50, 4, {3, 3, 0, 0, 1, 0}}, {0.00, 5, {0}}, {0.30, 6, {1, 1, 0, 0, 0, 2}}};
        ppc_gap top[3];
        double ms;
        uint32_t tot[PPG_N];
        int m = ppc_gap_top(g, 6, top, 3, &ms, tot);
        CHECK(m == 3 && top[0].pass == 2 && top[1].pass == 4 && top[2].pass == 6);   // ties: the earlier pass first
        CHECK(near(ms, 1.45) && tot[PPG_BARRIERS] == 11 && tot[PPG_LAYOUTS] == 7 && tot[PPG_DISPATCHES] == 1 && tot[PPG_UPDATES] == 1
              && tot[PPG_COPIES] == 1 && tot[PPG_CLEARS] == 2);
        CHECK(ppc_gap_top(g, 2, top, 3, &ms, tot) == 2 && top[0].pass == 2 && top[1].pass == 1);
        CHECK(ppc_gap_top(g, 0, top, 3, &ms, tot) == 0 && ms == 0 && tot[PPG_BARRIERS] == 0);
        char b[256];
        ppc_gap_fmt(b, sizeof b, g[1].c);
        CHECK(!strcmp(b, "4 barriers, 2 image layout changes, 1 dispatches"));
        ppc_gap_fmt(b, sizeof b, g[4].c);
        CHECK(!strcmp(b, "nothing recorded"));
    }
    printf("%s: %d checks, %d failed\n", bad ? "FAIL" : "ok", checks, bad);
    return bad != 0;
}
