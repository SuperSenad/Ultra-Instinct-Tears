// [UIT 0534] Test of TOTK_CMD_SIZE_HINT (src/gfx/nvn/nvn_cmd_hint.h, used by cmd_reserve in src/gfx/nvn/hle_nvn.c).
//  1. the first capacity: 64 KiB without a hint, for another buffer, or with the setting off; 5/4 of the last large
//     recording in 64 KiB steps with it; never below the first reserve; the hint capped at 64 MiB.
//  2. a recording model (the growth rule of cmd_reserve, copied here): the records written are byte for byte the same
//     with the hint on and off; only the reallocs differ.
//  3. timing of the model: command buffers recording ~330 KiB each (a test build 19 log's average for recordings that
//     become their handle), mostly through large appends (called lists), the handles freed a few frames later.
//     The heap here is glibc's, not Windows': the number is the model's, not the game's.
// cc -O2 -pthread -Wall -Werror -Isrc/gfx/nvn tools/tests/test_cmd_sizehint.c -o /tmp/t && /tmp/t
#include "../../src/gfx/nvn/nvn_cmd_hint.h"
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)
static uint64_t tnow(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
#define OP_RESERVE 64
typedef struct { uint8_t *seg, *cur, *end; } rec_t;   // the growth fields of cmd_t
static uint64_t g_reallocs, g_realloc_bytes;
static void reserve(rec_t *o, size_t need) {   // cmd_reserve's rule
    if (o->seg && o->cur + need + OP_RESERVE <= o->end) return;
    size_t used = o->seg ? (size_t)(o->cur - o->seg) : 0;
    size_t cap = o->seg ? (size_t)(o->end - o->seg) : 0;
    if (!cap) cap = cmd_hint_cap(o, need + OP_RESERVE);
    else { g_reallocs++; g_realloc_bytes += used; atomic_fetch_add(&g_cmd_hint_grows, 1); }
    while (used + need + OP_RESERVE > cap) cap *= 2;
    uint8_t *b = realloc(o->seg, cap); if (!b) { printf("out of memory\n"); exit(1); }
    o->seg = b; o->cur = b + used; o->end = b + cap;
}
static void put(rec_t *o, const uint8_t *src, size_t n) { reserve(o, n); memcpy(o->cur, src, n); o->cur += n; }
static uint8_t *take(rec_t *o, size_t *n) { uint8_t *b = o->seg; *n = (size_t)(o->cur - o->seg); cmd_hint_note(o, *n); o->seg = o->cur = o->end = NULL; return b; }

static uint8_t g_src[1 << 20];
// one frame: nb buffers record; returns a checksum of the records (the same with the hint on and off)
#define NB 8
#define KEEP 4
static uint8_t *g_live[KEEP][NB];
static uint64_t frame(rec_t *bufs, uint64_t seed, int f) {
    uint64_t sum = 1469598103934665603ull, s = seed;
    for (int b = 0; b < NB; b++) {
        rec_t *o = &bufs[b];
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        size_t target = (200u << 10) + (size_t)((s >> 33) % (260u << 10));   // 200-460 KiB, ~330 on average
        size_t n = 0;
        while (n < target) {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            size_t k = (s >> 40) % 16 ? 64 + ((s >> 20) % 4) * 64 : (16u << 10) + (size_t)((s >> 24) % (180u << 10));   // records, now and then a called list
            k &= ~(size_t)7;
            put(o, g_src + ((s >> 8) % (sizeof g_src - k)), k);
            n += k;
        }
        size_t got;
        uint8_t *h = take(o, &got);
        for (size_t i = 0; i < got; i += 4093) sum = (sum ^ h[i]) * 1099511628211ull;
        sum = (sum ^ got) * 1099511628211ull;
        free(g_live[f % KEEP][b]); g_live[f % KEEP][b] = h;   // handles live a few frames (control memory re-added)
    }
    return sum;
}

int main(int argc, char **argv) {
    int quick = argc > 1;
    for (size_t i = 0; i < sizeof g_src; i++) g_src[i] = (uint8_t)(i * 131 + (i >> 9));
    // 1. first capacities
    {
        int x, y;
        CHECK(cmd_hint_on() == 0, "TOTK_CMD_SIZE_HINT is not off by default");
        atomic_store(&g_cmd_hint_on, 1);
        CHECK(cmd_hint_cap(&x, 72) == CMD_HINT_MIN, "no hint: not 64 KiB");
        cmd_hint_note(&x, 330u << 10);
        size_t c = cmd_hint_cap(&x, 72);
        CHECK(c >= (330u << 10) + (330u << 10) / 4 && c % CMD_HINT_MIN == 0 && c < (330u << 10) * 2, "hint 330 KiB: first capacity %zu", c);
        CHECK(cmd_hint_cap(&y, 72) == CMD_HINT_MIN, "another buffer took x's hint");
        CHECK(cmd_hint_cap(&x, 4u << 20) >= (4u << 20), "below the first reserve");
        cmd_hint_note(&x, (size_t)1 << 32);
        CHECK(cmd_hint_cap(&x, 72) <= CMD_HINT_MAX + CMD_HINT_MAX / 4 + CMD_HINT_MIN, "hint not capped");
        atomic_store(&g_cmd_hint_on, 0);
        cmd_hint_note(&y, 1u << 20);
        CHECK(cmd_hint_cap(&x, 72) == CMD_HINT_MIN && cmd_hint_cap(&y, 72) == CMD_HINT_MIN, "off: not 64 KiB");
        atomic_store(&g_cmd_hint_on, 1);
        memset((void *)g_cmd_hint_key, 0, sizeof g_cmd_hint_key);
    }
    // 2 + 3. the model, the same seeds with the hint on and off
    for (int heap = 0; heap < 2; heap++) {
        if (heap) mallopt(M_MMAP_THRESHOLD, 256 << 20);   // large blocks in the heap: realloc moves and copies (no mremap)
        int frames = quick ? 60 : 600;
        double ms[2]; uint64_t sums[2], ra[2], rb[2];
        for (int on = 1; on >= 0; on--) {
            static rec_t bufs[NB];
            memset(bufs, 0, sizeof bufs);
            memset((void *)g_cmd_hint_key, 0, sizeof g_cmd_hint_key);
            atomic_store(&g_cmd_hint_on, on);
            g_reallocs = g_realloc_bytes = 0;
            uint64_t sum = 0, t0 = tnow();
            for (int f = 0; f < frames; f++) sum ^= frame(bufs, 1000 + (uint64_t)f, f) + (uint64_t)f;
            ms[on] = (tnow() - t0) / 1e6 / frames; sums[on] = sum; ra[on] = g_reallocs; rb[on] = g_realloc_bytes;
            for (int k = 0; k < KEEP; k++) for (int b = 0; b < NB; b++) { free(g_live[k][b]); g_live[k][b] = NULL; }
        }
        atomic_store(&g_cmd_hint_on, 1);
        CHECK(sums[0] == sums[1], "the records differ with the hint on and off");
        CHECK(ra[1] < ra[0], "the hint did not reduce reallocs (%llu vs %llu)", (unsigned long long)ra[1], (unsigned long long)ra[0]);
        printf("model (%s): %d buffers x ~330 KiB a frame: %.3f ms a frame, %.1f reallocs (%.2f MiB moved) with TOTK_CMD_SIZE_HINT=1; "
               "%.3f ms, %.1f reallocs (%.2f MiB) with 0 (synthetic)\n", heap ? "glibc, large blocks in the heap" : "glibc defaults", NB,
               ms[1], (double)ra[1] / frames, rb[1] / 1048576.0 / frames, ms[0], (double)ra[0] / frames, rb[0] / 1048576.0 / frames);
    }
    // the game's code uses the hint where the buffer is grown and where a large recording becomes its handle
    {
        FILE *f = fopen("src/gfx/nvn/hle_nvn.c", "rb");
        if (f) {
            static char src[8 << 20]; size_t n = fread(src, 1, sizeof src - 1, f); src[n] = 0; fclose(f);
            CHECK(strstr(src, "if (!cap) cap = cmd_hint_cap(o, need + OP_RESERVE);") != NULL, "cmd_reserve does not take the hint");
            CHECK(strstr(src, "cmd_hint_note(o, (size_t)(o->cur - o->seg));") != NULL, "nocopy_take does not note the size");
        } else printf("(source check skipped: run from the repository root)\n");
    }
    printf(fails ? "FAILED (%d)\n" : "all passed\n", fails);
    return fails != 0;
}
