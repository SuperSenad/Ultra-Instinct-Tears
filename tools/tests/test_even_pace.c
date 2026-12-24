// [UIT 0591] src/vk/even_pace.h
//   cc -O2 -Wall -Isrc/vk tools/tests/test_even_pace.c -o /tmp/even_pace -lm && /tmp/even_pace
#include <math.h>
#include <stdio.h>
#include "even_pace.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d %s\n", __LINE__, #c); fails++; } } while (0)
static unsigned r = 1;
static double rnd(void) { r = r * 1103515245u + 12345u; return ((r >> 16) % 1000) / 1000.0; }
// n frames of base ms (+- jit), one in every `every` longer by `extra`. Returns the share sent more than a quarter off the pace.
static double run(even_pace *p, uint64_t *t, int n, double base, double jit, int every, double extra, double *keep, double *rate, double *raw) {
    uint64_t last = 0, t0 = 0; int off = 0, m = 0, un = 0; double k = 0; static uint64_t seq;
    double avg = base + (every ? extra / every : 0);
    for (int i = 0; i < n; i++) {
        double ms = base + jit * (rnd() - 0.5) * 2 + (every && i % every == 0 ? extra : 0);
        *t += (uint64_t)(ms * 1e6);
        uint64_t d = even_pace_due(p, *t, ++seq);
        CHECK(d >= *t);
        CHECK(d <= *t + (uint64_t)(p->period * 0.91) || p->period == 0);
        if (last) CHECK(d > last);
        if (i > 200) {
            if (!t0) t0 = d; else { double x = (double)(d - last) / 1e6; m++; off += x > avg * 1.25 || x < avg * 0.75; un += ms > avg * 1.25; }
            k += (double)(d - *t) / 1e6;
        }
        last = d;
    }
    *keep = k / m; *rate = 1e9 * m / (double)(last - t0); *raw = (double)un / m;
    return (double)off / m;
}
int main(void) {
    even_pace p = {0};
    uint64_t t = 1000000000;
    double keep, rate, raw, off;
    CHECK(even_pace_due(&p, t, 0) == t);                                            // nothing known: at once
    off = run(&p, &t, 6000, 8.7, 0.4, 10, 4.5, &keep, &rate, &raw);                 // Lookout Landing at 4K
    printf("110 FPS with a long frame in ten: %.1f%% uneven -> %.1f%%, kept %.1f ms, %.1f FPS\n", raw * 100, off * 100, keep, rate);
    CHECK(raw > 0.09 && off < 0.01 && keep < 4.6 && fabs(rate - 1000 / 9.15) < 0.5);
    off = run(&p, &t, 20000, 16.667, 0.05, 0, 0, &keep, &rate, &raw);               // an even 60 after it: hardly kept
    printf("60 FPS, even: %.1f%% uneven, kept %.2f ms, %.2f FPS\n", off * 100, keep, rate);
    CHECK(off < 0.001 && keep < 1.5 && fabs(rate - 60) < 0.1);
    for (int fps = 60; fps <= 240; fps += 20) { even_pace q = {0}; off = run(&q, &t, 3000, 1000.0 / fps, 100.0 / fps, 0, 0, &keep, &rate, &raw); CHECK(off < 0.02 && fabs(rate / fps - 1) < 0.01); }
    // the game faster than the screen: 120 of 165 (140, 240) frames a second get here, evenly: they stay even
    for (int game = 140; game <= 240; game += 25) {
        even_pace q = {0}; uint64_t t0 = t, last = 0; int bad = 0;
        for (int i = 0; i < 3000; i++) {
            t += (uint64_t)((8.333 + 0.6 * (rnd() - 0.5)) * 1e6);
            uint64_t d = even_pace_due(&q, t, (uint64_t)((double)(t - t0) / 1e9 * game));
            CHECK(d >= t && d < t + 8000000);
            if (i > 200) bad += d - last > 10400000 || d - last < 6250000;
            last = d;
        }
        printf("%d FPS on a 120 Hz screen: %.1f%% uneven\n", game, bad / 28.0);
        CHECK(bad < 28);
    }
    // a hitch, a pause, frames that were given up: from there on at once again, never far behind
    t += 60000000; CHECK(even_pace_due(&p, t, 100000) == t);
    t += 3000000000ull; CHECK(even_pace_due(&p, t, 100001) == t);
    t += 16666667; even_pace_due(&p, t, 100002);
    for (int i = 0; i < 300; i++) { t += 16666667; even_pace_due(&p, t, 100003 + i); }
    t += 33333333; { uint64_t d = even_pace_due(&p, t, 100304); CHECK(d >= t && d < t + 3000000 && fabs(p.period - 16666667) < 200000); }   // one in between was never finished: the pace stays
    printf(fails ? "even pace: %d failed\n" : "even pace: all ok\n", fails);
    return fails != 0;
}
