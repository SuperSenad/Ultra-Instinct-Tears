// [UIT 0468] TOTK_VK_READBACK_RESET_WAIT (launcher: Performance > CPU+ > Shorter waits: only for results the game
// cleared (test); off by default; needs TOTK_VK_FENCE_EARLY): which of a submission's buffer copy backs the game's
// early fence return (UIT 0449, backend_vk.c mtl_fence_early_wait) still has to wait for.
// Before: a copy back of a range the CPU wrote since the GPU write was recorded always made the wait a full one
// (FE_B_WB), because the game might read that range expecting this submission's results. With this on, such a range
// makes the wait a full one only when it looks like the game cleared it to be filled again by the GPU:
//   - the CPU wrote it (the dirty test above), and
//   - it reads all zero in game memory now, and
//   - an earlier copy back of the same range brought GPU results that were not all zero.
// Any other CPU-written range (the CPU wrote data of its own, not a reset) does not hold the wait: the game reads what
// is in game memory now (the last copy back and its own writes), and this submission's copy back still lands when the
// submission retires, merged as before (the CPU's bytes win). Unknown ranges (no earlier copy back seen, or one that
// always brought zeros), ranges over RST_SCAN_MAX bytes and a full table all wait, as before. GPU-only ranges keep
// the UIT 0439 hold rule. FW_GM and the other FE_B_* rules are unchanged: a submission whose GPU work reads or writes
// game memory itself still waits in full.
// The rule (reset = recent CPU write + zero now + GPU results before) is the Triforce project's idea from its notes;
// written anew here. Box test: tools/tests/test_wbreset.c.
#ifndef VKB_WBRESET_H
#define VKB_WBRESET_H
#include <stdint.h>
#include <string.h>

enum { RST_N = 4096, RST_PROBE = 8, RST_SCAN_MAX = 65536 };
typedef struct { uint64_t lo, len; uint8_t used, seen_nz; } rst_ent;
typedef struct { rst_ent e[RST_N]; } rst_tab;   // (the caller's lock)

static inline unsigned rst_home(uint64_t lo, uint64_t len) {
    uint64_t h = (lo ^ (len << 40)) * 0x9E3779B97F4A7C15ull;
    return (unsigned)(h >> 52) & (RST_N - 1);
}
static inline int rst_all_zero(const uint8_t *m, uint64_t len) {
    uint64_t i = 0;
    for (; i + 8 <= len; i += 8) { uint64_t v; memcpy(&v, m + i, 8); if (v) return 0; }
    for (; i < len; i++) if (m[i]) return 0;
    return 1;
}
static inline rst_ent *rst_find(rst_tab *t, uint64_t lo, uint64_t len) {
    unsigned h = rst_home(lo, len);
    for (int i = 0; i < RST_PROBE; i++) {
        rst_ent *e = &t->e[(h + (unsigned)i) & (RST_N - 1)];
        if (e->used && e->lo == lo && e->len == len) return e;
    }
    return NULL;
}
// A copy back of [lo, lo + len) brought gpu[0..len) (the retire thread, or the early wait, as it lays it down)
static inline void rst_note(rst_tab *t, uint64_t lo, uint64_t len, const uint8_t *gpu) {
    if (!len || len > RST_SCAN_MAX) return;
    int nz = !rst_all_zero(gpu, len);
    rst_ent *e = rst_find(t, lo, len);
    if (!e) {
        unsigned h = rst_home(lo, len);
        for (int i = 0; i < RST_PROBE && !e; i++) { rst_ent *c = &t->e[(h + (unsigned)i) & (RST_N - 1)]; if (!c->used) e = c; }
        if (!e) e = &t->e[h];   // full there: the home slot is taken over (its range is unknown again: it waits)
        *e = (rst_ent){lo, len, 1, 0};
    }
    e->seen_nz |= (uint8_t)nz;
}
enum { RST_GO, RST_WAIT_RESET, RST_WAIT_UNKNOWN, RST_WAIT_BIG, RST_N_WHY };
// For a range the CPU wrote since the GPU write: mem: game memory there now. RST_GO: no need to wait for it.
static inline int rst_rule(rst_tab *t, uint64_t lo, uint64_t len, const uint8_t *mem) {
    if (len > RST_SCAN_MAX) return RST_WAIT_BIG;
    const rst_ent *e = rst_find(t, lo, len);
    if (!e) return RST_WAIT_UNKNOWN;
    int zero = rst_all_zero(mem, len);
    if (!zero) return RST_GO;   // the CPU's own data: not a reset
    return e->seen_nz ? RST_WAIT_RESET : RST_WAIT_UNKNOWN;
}
#endif
