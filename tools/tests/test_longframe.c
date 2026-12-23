/* [UIT 0543] Box test of src/gfx/uit_longframe.h: which frames get a "[long frame]" line.
 *  1. in front, the same answer as the test hle_nvn.c had before, on random frame and GPU times;
 *  2. a session like the 2026-12-10 one (11 ms frames, 2000 frames at the 30 FPS background cap, 11 ms again): no line for
 *     the time in the background, where the old test gave many; stutter before and right after it is still logged;
 *  3. a steady 30 FPS in front is not logged, one 60 ms frame in it is.
 *   cc -O1 -Wall -Werror -Isrc/gfx tools/tests/test_longframe.c -o /tmp/t/longframe && /tmp/t/longframe */
#include "uit_longframe.h"
#include <stdint.h>
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static uint64_t rs = 0x9E3779B97F4A7C15ull;
static double rnd(double a, double b) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return a + (b - a) * (double)(rs >> 11) / 9007199254740992.0; }

typedef struct { double ef, eg; } old_t;   // hle_nvn.c before 0543
static int old_long(old_t *o, double fr, double g) {
    int lf = fr > 20.0 && fr > 1.4 * o->ef, lg = g > 16.7 && g > 1.3 * o->eg;
    o->ef += ((fr < 3 * o->ef ? fr : 3 * o->ef) - o->ef) / 16;
    o->eg += ((g < 3 * o->eg ? g : 3 * o->eg) - o->eg) / 16;
    return lf || lg;
}

int main(void) {
    {   // 1
        uit_lf_means m = UIT_LF_MEANS_INIT; old_t o = {16.7, 8}; int n = 0;
        for (int i = 0; i < 200000; i++) {
            double fr = rnd(0, 1) < 0.05 ? rnd(15, 200) : rnd(7, 18), g = rnd(0, 1) < 0.02 ? -1 : rnd(0, 1) < 0.05 ? rnd(10, 40) : rnd(3, 12);
            int a = old_long(&o, fr, g), b = uit_lf_long(&m, fr, g, 0, 1);
            CHECK(a == b, "frame %d: old %d new %d", i, a, b);
            if (fails > 5) break;
            n += b;
        }
        CHECK(n > 1000, "only %d long frames made", n);
    }
    {   // 2
        uit_lf_means m = UIT_LF_MEANS_INIT; old_t o = {16.7, 8}; int was = 0, front = 0, back = 0, old_back = 0;
        for (int i = 0; i < 6000; i++) {
            int bg = i >= 2000 && i < 4000, hit = i == 1000 || i == 4001;
            double fr = bg ? rnd(32, 35) : hit ? 45 : rnd(10, 13), g = bg ? (rnd(0, 1) < 0.1 ? rnd(16, 19) : rnd(9, 12)) : rnd(9, 11);
            int a = old_long(&o, fr, g), b = uit_lf_long(&m, fr, g, bg || was, 1);
            if (bg || was) { back += b; old_back += a; } else { front += b; CHECK(b == hit, "frame %d in front: %d", i, b); }
            was = bg;
        }
        CHECK(back == 0, "%d long frames logged in the background", back);
        CHECK(front == 2, "%d of 2 stutters in front logged", front);
        CHECK(old_back > 20, "the old test gave only %d in the background: this case no longer shows the bug", old_back);
        printf("2000 frames in the background: %d lines before, %d now\n", old_back, back);
    }
    {   // 3
        uit_lf_means m = UIT_LF_MEANS_INIT; int n = 0;
        for (int i = 0; i < 600; i++) { int b = uit_lf_long(&m, i == 500 ? 60 : 33.3, 9, 0, 1); if (i > 100) n += b; }
        CHECK(n == 1, "steady 30 FPS with one 60 ms frame: %d lines", n);
        double before = m.fr;
        CHECK(!uit_lf_long(&m, 900, 900, 0, 0) && m.fr == before, "a record that is not whole counts");
    }
    printf(fails ? "FAILED\n" : "ok\n");
    return fails != 0;
}
