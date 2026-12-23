// [UIT 0574] src/vk/fg_pace.h
//   cc -O2 -Wall -Isrc/vk tools/tests/test_fg_pace.c -o /tmp/fg_pace && /tmp/fg_pace
#include <stdio.h>
#include "fg_pace.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d %s\n", __LINE__, #c); fails++; } } while (0)
int main(void) {
    fg_pace p = {0};
    uint64_t t = 1000000000, d, n = 100;
    CHECK(fg_pace_gen(&p, t, ++n) == t);                                // the first one: nothing known
    for (int i = 0; i < 50; i++) { t += 16666667; d = fg_pace_gen(&p, t, ++n) - t; CHECK(d > 8300000 && d < 8350000); }
    for (int i = 0; i < 200; i++) { t += i & 1 ? 15666667 : 17666667; d = fg_pace_gen(&p, t, ++n) - t; CHECK(d > 8200000 && d < 8470000); }   // jitter is smoothed
    t += 33333333; n++; d = fg_pace_gen(&p, t, ++n) - t; CHECK(d > 8200000 && d < 8470000);   // [UIT 0575] a frame that was not shown: the same speed
    t += 33333333; d = fg_pace_gen(&p, t, ++n) - t; CHECK(d > 16600000 && d < 16700000);   // half the speed: at once
    t += 8333333; d = fg_pace_gen(&p, t, ++n) - t; CHECK(d > 4100000 && d < 4200000);
    t += 500000000; CHECK(fg_pace_gen(&p, t, ++n) == t);                // a gap
    t += 16666667; d = fg_pace_gen(&p, t, ++n) - t; CHECK(d > 8300000 && d < 8350000);
    CHECK(fg_pace_gen(&p, t - 5, ++n) == t - 5);                        // a clock that went back
    printf(fails ? "%d FAILED\n" : "ok\n", fails);
    return fails != 0;
}
