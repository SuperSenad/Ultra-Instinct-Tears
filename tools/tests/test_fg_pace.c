// [UIT 0574] src/vk/fg_pace.h
//   cc -O2 -Wall -Isrc/vk tools/tests/test_fg_pace.c -o /tmp/fg_pace -lm && /tmp/fg_pace
#include <math.h>
#include <stdio.h>
#include "fg_pace.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d %s\n", __LINE__, #c); fails++; } } while (0)
// [UIT 0579] the present thread with frames that come 16.67 ms apart, each up to jit ms late (the same every run); keep: the new way.
// Returns the frames that were shown with their pair, of 6000; *late: the longest a frame waited from being finished to its pair's start.
static int sim(double jit, int keep, double *late) {
    fg_pace p = {0};
    double arr[6000], now = 0, busy = 0;
    unsigned r = 1;
    for (int i = 0; i < 6000; i++) { r = r * 1103515245u + 12345u; arr[i] = i * 16.6667 + jit * ((r >> 16) % 1000) / 1000.0; }
    for (int i = 1; i < 6000; i++) if (arr[i] < arr[i - 1]) arr[i] = arr[i - 1] + 0.1;
    int shown = 0, next = 0;
    *late = 0;
    fg_out o[4] = {{0}};
    while (next < 6000 || fg_next(o, 4) >= 0) {
        if (fg_next(o, 4) < 0 && next < 6000 && arr[next] > now) now = arr[next];
        for (; next < 6000 && arr[next] <= now; next++) {   // finished meanwhile
            int f = 0;
            while (f < 4 && o[f].pending) f++;
            o[f] = (fg_out){1, keep, (uint64_t)next + 1};
            for (int d; (d = fg_drop(o, 4)) >= 0;) o[d].pending = 0;
        }
        int k = fg_next(o, 4);
        o[k].pending = 0;
        double w = now - arr[o[k].seq - 1];
        if (w > *late) *late = w;
        now += 0.4;   // the generated picture goes out
        double due = (double)fg_pace_gen(&p, (uint64_t)(now * 1e6) + 1000000000ull, o[k].seq, fg_next(o, 4) >= 0 || (next < 6000 && arr[next] <= now)) / 1e6 - 1000;
        now = due > now ? due : now;
        now += 0.4;   // the game's own
        shown++;
    }
    (void)busy;
    return shown;
}
int main(void) {
    fg_pace p = {0};
    uint64_t t = 1000000000, d, n = 100;
    CHECK(fg_pace_gen(&p, t, ++n, 0) == t);                                // the first one: nothing known
    for (int i = 0; i < 50; i++) { t += 16666667; d = fg_pace_gen(&p, t, ++n, 0) - t; CHECK(d > 8300000 && d < 8350000); }
    for (int i = 0; i < 200; i++) { t += i & 1 ? 15666667 : 17666667; d = fg_pace_gen(&p, t, ++n, 0) - t; CHECK(d > 8200000 && d < 8470000); }   // jitter is smoothed
    t += 33333333; n++; d = fg_pace_gen(&p, t, ++n, 0) - t; CHECK(d > 8200000 && d < 8470000);   // [UIT 0575] a frame that was not shown: the same speed
    t += 33333333; d = fg_pace_gen(&p, t, ++n, 0) - t; CHECK(d > 16600000 && d < 16700000);   // half the speed: at once
    t += 8333333; d = fg_pace_gen(&p, t, ++n, 0) - t; CHECK(d > 4100000 && d < 4200000);
    t += 500000000; CHECK(fg_pace_gen(&p, t, ++n, 0) == t);                // a gap
    t += 16666667; d = fg_pace_gen(&p, t, ++n, 0) - t; CHECK(d > 8300000 && d < 8350000);
    CHECK(fg_pace_gen(&p, t - 5, ++n, 0) == t - 5);                        // a clock that went back
    d = 0;   // the next one waits already: half the wait
    p = (fg_pace){0}; n = 0; t = 1000000000; fg_pace_gen(&p, t, ++n, 0);
    t += 16666667; d = fg_pace_gen(&p, t, ++n, 1) - t; CHECK(d > 4100000 && d < 4200000);
    // [UIT 0580] just below the screen's rate, only near half of it
    CHECK(fabs(1e9 / fg_period(16666666, 120) - 59.1) < 0.01 && fabs(1e9 / fg_period(16666666, 119.88) - 59.04) < 0.01);
    CHECK(fg_period(16666666, 144) == 16666666 && fg_period(8333333, 120) == 8333333 && fg_period(16666666, 60) == 16666666);
    CHECK(fabs(1e9 / fg_period(33333333, 60) - 29.55) < 0.01 && fg_period(0, 120) == 0 && fg_period(16666666, 0) == 16666666);
    // which finished frame goes out, and which is given up
    fg_out o[4] = {{1, 1, 5}, {0, 1, 3}, {1, 1, 6}, {0, 0, 0}};
    CHECK(fg_next(o, 4) == 0 && fg_drop(o, 4) == -1);
    o[1] = (fg_out){1, 1, 7}; CHECK(fg_drop(o, 4) == 0);          // a third: the oldest goes
    o[1].gen = 0; CHECK(fg_drop(o, 4) == 0); o[0].pending = 0; CHECK(fg_drop(o, 4) == 2);   // the newest has none (a cut): only it counts
    CHECK(fg_next(&o[3], 1) == -1 && fg_drop(&o[3], 1) == -1);
    double late;
    for (double j = 0; j <= 14; j += 2) {
        double l0;
        int old = sim(j, 0, &l0), now = sim(j, 1, &late);
        printf("frames up to %2.0f ms late: %d of 6000 shown before, %d now (longest wait %.1f ms)\n", j, old, now, late);
        CHECK(now >= old && now >= 5990 && late < 20);
    }
    printf(fails ? "%d FAILED\n" : "ok\n", fails);
    return fails != 0;
}
