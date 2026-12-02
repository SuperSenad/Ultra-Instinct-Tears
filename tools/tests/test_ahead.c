// [UIT 0477] Box test: the frame-ahead rules (src/gfx/uit_ahead.h).
// cc -O2 -Isrc/gfx tools/tests/test_ahead.c -o /tmp/test_ahead && /tmp/test_ahead
#include <stdio.h>
#include "uit_ahead.h"
static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static int gm[256];       // 1: reads game memory, -1: unknown
static int clean(void *ctx, uint64_t f) { (void)ctx; return gm[f] < 0 ? -1 : !gm[f]; }
int main(void) {
    ua_frames s = {0};
    int why;
    CHECK(ua_target(s.p0, s.p1, 10, 0, clean, NULL, &why) == 10 && why == UA_NO_FRAMES);
    ua_present(&s, 10); ua_present(&s, 20);                       // frames end at fences 10 and 20
    CHECK(ua_target(s.p0, s.p1, 20, 12, clean, NULL, &why) == 12 && why == UA_LATE);   // waits for 10, already passed: done
    CHECK(ua_target(s.p0, s.p1, 20, 5, clean, NULL, &why) == 10 && why == UA_LATE);    // waits for the frame before
    CHECK(ua_target(s.p0, s.p1, 20, 20, clean, NULL, &why) == 20 && why == UA_DONE);
    CHECK(ua_target(s.p0, s.p1, 25, 5, clean, NULL, &why) == 25 && why == UA_NOT_LAST); // newer than the last present
    CHECK(ua_target(s.p0, s.p1, 8, 5, clean, NULL, &why) == 8 && why == UA_NOT_LAST);   // older: exact
    gm[15] = 1;
    CHECK(ua_target(s.p0, s.p1, 20, 5, clean, NULL, &why) == 20 && why == UA_GAME_MEMORY);
    gm[15] = -1;
    CHECK(ua_target(s.p0, s.p1, 20, 5, clean, NULL, &why) == 20 && why == UA_UNKNOWN);
    gm[15] = 0;
    gm[10] = 1;   // the older frame's own last submission is not in the range
    CHECK(ua_target(s.p0, s.p1, 20, 5, clean, NULL, &why) == 10 && why == UA_LATE);
    ua_present(&s, 200);
    CHECK(ua_target(s.p0, s.p1, 200, 5, clean, NULL, &why) == 200 && why == UA_TOO_MANY);
    printf(bad ? "test_ahead: %d failure(s)\n" : "test_ahead: ok\n", bad);
    return bad != 0;
}
