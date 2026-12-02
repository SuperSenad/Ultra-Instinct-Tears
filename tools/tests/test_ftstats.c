// [UIT 0475] src/gfx/uit_ftstats.h: frame-time spread of the 300-frame timing line.
// cc -O2 -Isrc/gfx tools/tests/test_ftstats.c -o /tmp/t/ftstats -lm && /tmp/t/ftstats
#include "uit_ftstats.h"
#include <stdio.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define NEAR(a, b, e) (fabs((a) - (b)) < (e))

int main(void) {
    double v[300];
    for (int i = 0; i < 300; i++) v[i] = 16.667;   // steady
    uit_ftstats s = uit_ft_stats(v, 300);
    CHECK(s.n == 300 && NEAR(s.mean, 16.667, 1e-9) && NEAR(s.sd, 0, 1e-9) && NEAR(s.mean_change, 0, 1e-9) && NEAR(s.low1_fps, 60.0, 0.01));
    for (int i = 0; i < 300; i++) v[i] = i % 2 ? 20.0 : 12.0;   // judder: 12/20 alternating
    s = uit_ft_stats(v, 300);
    CHECK(NEAR(s.mean, 16.0, 1e-9) && NEAR(s.sd, 4.0, 1e-9) && NEAR(s.mean_change, 8.0, 1e-9) && NEAR(s.low1_fps, 50.0, 0.01));
    for (int i = 0; i < 300; i++) v[i] = 13.0;   // run 3: a spike every 9th frame, one 47 ms hitch
    for (int i = 8; i < 300; i += 9) v[i] = 17.0;
    v[150] = 47.0;
    s = uit_ft_stats(v, 300);   // the slowest 1% (3 frames): 47, 17, 17 -> 27 ms -> 37 fps
    CHECK(NEAR(s.low1_fps, 1000.0 / 27.0, 0.01) && s.sd > 1.5 && s.sd < 3.0);
    CHECK(uit_ft_stats(v, 1).low1_fps > 0 && uit_ft_stats(v, 0).n == 0);
    printf(fails ? "FAILED (%d)\n" : "ok\n", fails);
    return fails != 0;
}
