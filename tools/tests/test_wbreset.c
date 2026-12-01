// [UIT 0468] Box test of the reset-only readback rule (src/gfx/vkb_wbreset.h).
//  - a range never copied back, or copied back only as zeros, waits when it reads zero; a CPU write of its own data
//    (not all zero) never waits; zero after GPU results waits (a reset); ranges over RST_SCAN_MAX wait;
//  - the table: exact (lo, len) match only, collisions take the home slot over (the old range is unknown: it waits),
//    nothing is ever reported GO for a range whose entry was lost.
//  - a replay of a game-like pattern: a counter buffer the CPU clears each frame and the GPU fills (must always wait),
//    a parameter block the CPU rewrites with data (never waits), and a buffer the GPU fills with zeros (waits).
// cc -O2 -Wall -Werror -Isrc/gfx tools/tests/test_wbreset.c -o /tmp/t && /tmp/t
#include "vkb_wbreset.h"
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
static rst_tab T;

int main(void) {
    uint8_t z[256] = {0}, d[256];
    for (int i = 0; i < 256; i++) d[i] = (uint8_t)(i * 7 + 1);
    CHECK(rst_rule(&T, 0x1000, 64, z) == RST_WAIT_UNKNOWN, "unknown zero range waits");
    CHECK(rst_rule(&T, 0x1000, 64, d) == RST_WAIT_UNKNOWN, "unknown range waits (no entry)");
    rst_note(&T, 0x1000, 64, z);
    CHECK(rst_rule(&T, 0x1000, 64, z) == RST_WAIT_UNKNOWN, "zeros only so far: still unknown");
    CHECK(rst_rule(&T, 0x1000, 64, d) == RST_GO, "CPU data in it: go");
    rst_note(&T, 0x1000, 64, d);
    CHECK(rst_rule(&T, 0x1000, 64, z) == RST_WAIT_RESET, "zero after GPU results: a reset, waits");
    CHECK(rst_rule(&T, 0x1000, 64, d) == RST_GO, "data: go");
    rst_note(&T, 0x1000, 64, z);
    CHECK(rst_rule(&T, 0x1000, 64, z) == RST_WAIT_RESET, "results once seen stay seen");
    CHECK(rst_rule(&T, 0x1000, 32, z) == RST_WAIT_UNKNOWN && rst_rule(&T, 0x1008, 64, z) == RST_WAIT_UNKNOWN, "exact match only");
    static uint8_t big[RST_SCAN_MAX + 16];
    rst_note(&T, 0x900000, RST_SCAN_MAX + 1, big);
    CHECK(rst_rule(&T, 0x900000, RST_SCAN_MAX + 1, big) == RST_WAIT_BIG, "big ranges wait");
    uint8_t one[9] = {0}; one[8] = 1;
    CHECK(!rst_all_zero(one, 9) && rst_all_zero(one, 8) && rst_all_zero(one, 0), "zero scan tail");
    // collisions: fill far more ranges than the table holds; a GO answer must always come from that exact range's notes
    srand(7);
    static uint64_t los[20000]; static uint8_t nz[20000];
    for (int i = 0; i < 20000; i++) { los[i] = 0x10000000ull + (uint64_t)i * 0x40; nz[i] = (uint8_t)(rand() & 1); rst_note(&T, los[i], 64, nz[i] ? d : z); }
    int bad = 0, kept = 0;
    for (int i = 0; i < 20000; i++) {
        int r = rst_rule(&T, los[i], 64, z);
        if (r == RST_WAIT_RESET) { kept++; if (!nz[i]) bad++; }
        if (rst_rule(&T, los[i], 64, d) == RST_GO && !rst_find(&T, los[i], 64)) bad++;
    }
    CHECK(!bad, "a lost or wrong entry gave a wrong answer (%d)", bad);
    printf("table: %d of the ~10000 ranges with results still known after 20000 notes (the rest wait, as before)\n", kept);
    // the game-like replay over 300 frames
    memset(&T, 0, sizeof T);
    uint8_t counter[16], params[128], gz[64] = {0};
    int must_wait = 0, waited = 0, went = 0, params_wait = 0, zero_wait = 0;
    for (int f = 0; f < 300; f++) {
        memset(counter, 0, sizeof counter);   // CPU clears the counters (a reset) ...
        for (int i = 0; i < 128; i++) params[i] = (uint8_t)(f + i + 1);   // ... and writes new parameters
        if (f) {   // the wait for this frame's submission
            must_wait++;
            if (rst_rule(&T, 0x2000, 16, counter) != RST_GO) waited++;
            if (rst_rule(&T, 0x3000, 128, params) == RST_GO) went++; else params_wait++;
            if (rst_rule(&T, 0x4000, 64, gz) != RST_GO) zero_wait++;
        }
        uint8_t res[16]; for (int i = 0; i < 16; i++) res[i] = (uint8_t)(f * 3 + i + 1);   // the GPU's counts
        rst_note(&T, 0x2000, 16, res); rst_note(&T, 0x3000, 128, params); rst_note(&T, 0x4000, 64, gz);
    }
    CHECK(waited == must_wait, "the cleared counters must always wait (%d of %d)", waited, must_wait);
    CHECK(params_wait == 0 && went == must_wait, "CPU parameter data must not wait (%d waited)", params_wait);
    CHECK(zero_wait == must_wait, "a range the GPU only ever fills with zeros must wait (%d of %d)", zero_wait, must_wait);
    printf("replay: counters waited %d/%d, parameters went %d/%d, zero-filled waited %d/%d\n", waited, must_wait, went, must_wait, zero_wait, must_wait);
    printf(fails ? "FAIL (%d)\n" : "ok\n", fails);
    return fails != 0;
}
