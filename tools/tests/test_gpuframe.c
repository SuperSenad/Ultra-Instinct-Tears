// [UIT native] Box test: the per-frame GPU time ring (src/gfx/vkb_gpuframe.h). Frames' submissions summed into their
// frame, an entry reused by a later frame reads as that frame only, unknown frames read -1, the span covers all.
// cc -O2 -Isrc/gfx tools/tests/test_gpuframe.c -o /tmp/test_gpuframe && /tmp/test_gpuframe
#include <stdio.h>
#include <math.h>
#include "vkb_gpuframe.h"
static gpu_frame g[GFN];
static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
int main(void) {
    CHECK(gpu_frame_ms(g, 0) == -1 && gpu_frame_ms(g, 5) == -1);
    gpu_frame_put(g, 0, 100, 200, 1000000);            // frame 0: 1 ms
    CHECK(fabs(gpu_frame_ms(g, 0) - 1.0) < 1e-9);
    for (uint64_t f = 1; f < 3 * GFN; f++)            // three submissions a frame: 2 + 3 + 4 ms
        for (int k = 0; k < 3; k++) gpu_frame_put(g, f, f * 1000 + k * 10, f * 1000 + k * 10 + 5, (uint64_t)(2 + k) * 1000000);
    CHECK(fabs(gpu_frame_ms(g, 3 * GFN - 1) - 9.0) < 1e-9);
    CHECK(gpu_frame_ms(g, GFN - 1) == -1);             // overwritten by 2 * GFN - 1, then 3 * GFN - 1
    CHECK(gpu_frame_ms(g, 0) == -1);
    uint64_t a, b;
    CHECK(gpu_frame_span(g, 2 * GFN + 7, &a, &b) && a == (2 * GFN + 7) * 1000ull && b == (2 * GFN + 7) * 1000ull + 25);
    CHECK(!gpu_frame_span(g, 7, &a, &b) && a == 0 && b == 0);
    gpu_frame_put(g, 3 * GFN, 50, 60, 500000);          // a submission that ended late, began early: the span widens
    gpu_frame_put(g, 3 * GFN, 10, 90, 500000);
    CHECK(gpu_frame_span(g, 3 * GFN, &a, &b) && a == 10 && b == 90 && fabs(gpu_frame_ms(g, 3 * GFN) - 1.0) < 1e-9);
    {   // [UIT 0476] busy: overlapping submissions count once, gaps not at all
        uint64_t le = 0;
        CHECK(gpu_busy_part(&le, 100, 200) == 100 && le == 200);
        CHECK(gpu_busy_part(&le, 150, 260) == 60 && le == 260);    // began before the last one ended
        CHECK(gpu_busy_part(&le, 170, 240) == 0 && le == 260);     // wholly inside
        CHECK(gpu_busy_part(&le, 300, 350) == 50 && le == 350);    // after a 40-tick gap: the gap is not busy
        gpu_frame_put2(g, 4 * GFN, 0, 10, 3000000, 2000000);
        gpu_frame_put2(g, 4 * GFN, 0, 20, 3000000, 1000000);
        CHECK(fabs(gpu_frame_ms(g, 4 * GFN) - 6.0) < 1e-9 && fabs(gpu_frame_busy_ms(g, 4 * GFN) - 3.0) < 1e-9);
        gpu_frame_put(g, 4 * GFN + 1, 0, 10, 2000000);              // the plain put: busy = its duration
        CHECK(fabs(gpu_frame_busy_ms(g, 4 * GFN + 1) - 2.0) < 1e-9 && gpu_frame_busy_ms(g, 5) == -1);
    }
    {   // [UIT 0544] a submission in parts: the waits between them are not busy
        uint64_t le = 0, p[] = {200, 500, 600, 550, 700, 900};   // [100,200] [500,600] [550,700] [900,1000]
        CHECK(gpu_busy_parts(&le, 100, 1000, p, 3) == 100 + 100 + 100 + 100 && le == 1000);
        le = 0; CHECK(gpu_busy_parts(&le, 100, 1000, p, 0) == 900);              // one part: first to last, as before
        CHECK(gpu_busy_parts(&le, 950, 1300, p, 0) == 300 && le == 1300);        // overlaps the one before
        uint64_t full[] = {400, 390, 800, 790};                                  // never waited: the same as one part
        le = 0; CHECK(gpu_busy_parts(&le, 100, 1000, full, 2) == 900);
        uint64_t odd[] = {50, 1200};                                             // stamps out of order: nothing negative
        le = 0; CHECK(gpu_busy_parts(&le, 100, 1000, odd, 1) == 0);
    }
    printf(bad ? "test_gpuframe: %d failure(s)\n" : "test_gpuframe: ok\n", bad);
    return bad != 0;
}
