/* [UIT 0545] Box test of src/vk/latency_rules.h (NVIDIA Reflex, src/vk/latency.c):
 *  1. ids: with pictures shown a varying number of frames behind the newest finished one, every present carries its own
 *     frame's id, ids only go up, a repaint and an unknown frame have none; the rule before 0545 gave wrong ids;
 *  2. the wait's limit follows the usual frame time, within 4..50 ms, and one very long frame hardly moves it;
 *  3. signals late as on 2026-12-21 (about 9 in 300 frames) stop the waiting within about 10 s; a burst after loading and
 *     one late signal every 150 frames never do.
 *  4. [UIT 0547] submits and frames: every submit of a shown frame carries its own id, start comes once before the first
 *     and end once after the last, a frame that was dropped is ended by the next one, late work of an ended frame has no id.
 *   cc -O1 -Wall -Werror -Isrc/vk tools/tests/test_latency.c -o /tmp/t/latency && /tmp/t/latency */
#include "latency_rules.h"
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs % n); }

static int run(int frames, int burst, int every, int *stopped_at) {   // late: the first `burst` frames, then 1 in `every` at random
    lat_guard g = {0};
    uint64_t t = 1000000000ull;
    *stopped_at = 0;
    for (int f = 1; f <= frames; f++) {
        t += 10500000;
        if ((f <= burst || (every && !rnd((uint32_t)every))) && lat_guard_late(&g)) { *stopped_at = f; return 1; }
        lat_guard_frame(&g, t);
    }
    return 0;
}

int main(void) {
    {   // 1
        uint64_t last = 0, old_last = 0, shown = 0; int with = 0, old_wrong = 0;
        for (uint64_t ended = 1; ended <= 20000; ended++) {
            uint64_t lag = rnd(3), s = ended > lag ? ended - lag : 0;
            if (s < shown) s = shown;                      // pictures come in order; the same one again: a repaint
            uint64_t id = lat_present_id(s, ended, last);
            CHECK(id == (s > shown ? s : 0), "ended %llu shown %llu: id %llu", (unsigned long long)ended, (unsigned long long)s, (unsigned long long)id);
            if (id) { CHECK(id > last, "ids must go up"); last = id; with++; }
            uint64_t old = ended > old_last ? ended : 0;   // before 0545: the newest finished frame
            if (old) { old_wrong += old != s; old_last = old; }
            shown = s;
            if (fails > 5) break;
        }
        CHECK(with > 10000 && old_wrong > 5000, "with an id %d, wrong before %d", with, old_wrong);
        CHECK(!lat_present_id(0, 10, 3) && !lat_present_id(3, 10, 3) && !lat_present_id(11, 10, 3) && lat_present_id(10, 10, 3) == 10, "edges");
        printf("20000 frames: the old rule gave %d presents another frame's id, the new one none\n", old_wrong);
    }
    {   // 2
        lat_guard g = {0};
        CHECK(lat_guard_limit(&g) == 50000000ull, "unknown: 50 ms");
        uint64_t t = 5;
        for (int i = 0; i < 400; i++) lat_guard_frame(&g, t += 10000000);
        CHECK(lat_guard_limit(&g) > 9900000 && lat_guard_limit(&g) < 10100000, "10 ms frames: %llu ns", (unsigned long long)lat_guard_limit(&g));
        lat_guard_frame(&g, t += 5000000000ull);           // a 5 s load
        CHECK(lat_guard_limit(&g) < 11000000, "after a load: %llu ns", (unsigned long long)lat_guard_limit(&g));
        for (int i = 0; i < 400; i++) lat_guard_frame(&g, t += 33300000);
        CHECK(lat_guard_limit(&g) > 33000000 && lat_guard_limit(&g) < 34000000, "33 ms frames");
        for (int i = 0; i < 400; i++) lat_guard_frame(&g, t += 1000000);
        CHECK(lat_guard_limit(&g) == 4000000, "never under 4 ms");
        for (int i = 0; i < 400; i++) lat_guard_frame(&g, t += 200000000);
        CHECK(lat_guard_limit(&g) == 50000000, "never over 50 ms");
    }
    {   // 3
        int at, worst = 0;
        for (int k = 0; k < 200; k++) {
            CHECK(run(20000, 0, 33, &at), "9 late in 300 frames did not stop it");
            if (at > worst) worst = at;
        }
        CHECK(worst < 3000, "slowest stop at frame %d", worst);
        CHECK(!run(20000, 10, 0, &at), "10 late ones in a row after loading stopped it");
        lat_guard g = {0}; int stop = 0;
        for (int f = 1; f <= 100000; f++) { if (f % 150 == 0) stop |= lat_guard_late(&g); lat_guard_frame(&g, (uint64_t)f * 10000000); }
        CHECK(!stop, "one late in 150 frames stopped it");
        printf("late 9 times in 300 frames: stopped by frame %d at the latest (200 runs)\n", worst);
    }
    {   // 4
        lat_submits s = {0};
        uint64_t started = 0, ended = 0, tags = 0, wrong = 0, dropped = 0, late = 0;
        for (uint64_t f = 1; f <= 5000; f++) {
            int parts = 1 + (int)rnd(12), drop = !rnd(20);
            for (int k = 0; k < parts; k++) {
                uint64_t prev = 0, want = f;
                if (k && !rnd(10)) want = f - 1;        // work of the frame before, still arriving
                int r = lat_submit(&s, want, &prev);
                if (want != f) { late++; if (r) wrong++; continue; }
                if (!(r & LAT_TAG)) wrong++;
                if (((r & LAT_START) != 0) != (started != f)) wrong++;
                if (r & LAT_END_BEFORE) { if (prev != f - 1 || ended == prev) wrong++; ended = prev; dropped++; }
                if (r & LAT_START) { if (ended != f - 1) wrong++; started = f; }
                tags++;
            }
            if (!drop) { if (!lat_submit_last(&s, f)) wrong++; ended = f; if (lat_submit_last(&s, f)) wrong++; }
        }
        CHECK(!wrong, "submits: %llu wrong", (unsigned long long)wrong);
        CHECK(tags > 5000 && dropped > 100 && late > 500, "submits: the cases were not all met");
        uint64_t prev; CHECK(!lat_submit(&s, 0, &prev) && !lat_submit_last(&s, 0), "frame 0 is no frame");
    }
    printf(fails ? "FAILED\n" : "ok\n");
    return fails != 0;
}
