// [UIT 0470] Box test of the in-run A/B (src/gfx/uit_ab.h): parsing, the phase plan (A first, alternating, back to A
// at the end, nothing after), the settle time not counted, GPU times landing in the phase their frame was counted in,
// and the summary on a simulated run where B is 1 ms slower (found) and on one where both are the same (no clear
// difference).
// cc -O2 -Wall -Werror -Isrc/gfx tools/tests/test_ab.c -o /tmp/t -lm && /tmp/t
#include "uit_ab.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void run(uit_ab *a, double b_extra, int *sets, int *last, uint64_t *t_end) {
    uint64_t now = 1000, f = 0;
    unsigned s = 99;
    *sets = 0; *last = -1;
    int cur = a->a_val;
    while (!a->done && f < 200000) {
        s = s * 1103515245u + 12345u;
        double fr = 16.7 + ((s >> 16) % 100) / 100.0 - 0.5 + (cur != a->a_val ? b_extra : 0);
        int ended, v = uit_ab_frame(a, now, ++f, fr, 2.0, &ended);
        if (v >= 0) { (*sets)++; *last = v; cur = v; }
        if (f > 8) uit_ab_gpu(a, f - 8, 10.0 + (cur != a->a_val ? b_extra / 2 : 0));
        now += (uint64_t)(fr * 1e6);
    }
    *t_end = now;
}
int main(void) {
    CHECK(uit_ab_parse("copy") == AB_COPY && uit_ab_parse("passparts") == AB_PASSPARTS && uit_ab_parse("fencereset") == AB_FENCERESET, "keys");
    CHECK(uit_ab_parse(NULL) == AB_NONE && uit_ab_parse("") == AB_NONE && uit_ab_parse("Copy") == AB_NONE && uit_ab_parse("-") == AB_NONE, "off / unknown");
    uit_ab a;
    uit_ab_init(&a, AB_COPY, 1, "1", "3");
    CHECK(a.ph_ns == 5000000000ull && a.nph == 2, "clamped: 5 s, 2 phases (%d)", a.nph);
    uit_ab_init(&a, AB_COPY, 1, NULL, NULL);
    CHECK(a.ph_ns == 30000000000ull && a.nph == 8, "defaults 30 s, 8 phases");
    CHECK(uit_ab_value(&a, 0) == 1 && uit_ab_value(&a, 1) == 0 && uit_ab_value(&a, 7) == 0, "A = own value, B = the other");
    int sets, last; uint64_t te;
    run(&a, 1.0, &sets, &last, &te);
    CHECK(a.done && sets == 9 && last == 1, "8 phases: 9 changes, back to A (%d, %d)", sets, last);
    int ended; CHECK(uit_ab_frame(&a, te + 1, 1, 16, 0, &ended) == -1 && ended == -1, "nothing after the end");
    uint64_t expect = (uint64_t)((30 - AB_SETTLE_S) * 1000 / 16.7);
    for (int p = 0; p < 8; p++) CHECK(a.ph[p].frames > expect * 9 / 10 && a.ph[p].frames < expect * 11 / 10, "phase %d frames %llu (settle not counted)", p, (unsigned long long)a.ph[p].frames);
    for (int p = 0; p < 8; p++) CHECK(a.ph[p].gpu_n + 10 >= a.ph[p].frames, "phase %d got its GPU times", p);
    char b[1024];
    uit_ab_fmt_phase(&a, 1, b, (int)sizeof b); printf("%s\n", b);
    CHECK(strstr(b, "phase 2 of 8 (B, off)") != NULL, "phase line");
    uit_ab_fmt_summary(&a, b, (int)sizeof b); printf("%s\n", b);
    ab_side A, B; uit_ab_side(&a, 0, 8, &A); uit_ab_side(&a, 1, 8, &B);
    CHECK(fabs(B.ms - A.ms - 1.0) < 0.1 && fabs(B.gpu - A.gpu - 0.5) < 0.1 && !strstr(b, "no clear"), "B is 1 ms slower and the summary says so");
    uit_ab_init(&a, AB_FENCE, 0, "10", "4");
    run(&a, 0.0, &sets, &last, &te);
    uit_ab_fmt_summary(&a, b, (int)sizeof b); printf("%s\n", b);
    CHECK(a.done && last == 0 && strstr(b, "no clear difference"), "same both sides: no clear difference");
    uit_ab_init(&a, AB_RAMP, 1, "10", "4");
    uint64_t now = 0; int e;
    for (uint64_t f = 1; f < 100; f++) uit_ab_frame(&a, now += 16700000, f, 16.7, 0, &e);
    uit_ab_fmt_summary(&a, b, (int)sizeof b);
    CHECK(strstr(b, "not enough finished phases") != NULL, "early summary (%s)", b);
    uit_ab_init(&a, AB_NONE, 1, NULL, NULL);
    CHECK(uit_ab_frame(&a, 5, 1, 16, 0, &e) == -1, "off: nothing");
    printf(fails ? "FAIL (%d)\n" : "ok\n", fails);
    return fails != 0;
}
