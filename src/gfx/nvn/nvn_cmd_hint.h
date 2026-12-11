// [UIT 0534] TOTK_CMD_SIZE_HINT (Performance > Expert tuning > GPU command recording > Start large command recordings at their last size, default Off;
// 1 = on). Off by default: in tools/tests/test_cmd_sizehint.c's model it halves the buffer growths (about 19 -> 10
// reallocs and 2.1 -> 1.3 MiB moved a frame) but the time a frame did not improve consistently on the test heap; the
// game's heap is Windows', where it has not been measured yet. A recording of 32 KiB or more becomes its handle
// without a copy (0385), so the command buffer's next recording starts a new host buffer at 64 KiB and doubles it
// with realloc as it fills: a 329 KiB recording (the average in a test build 19 log: 83,828 of them, 26,959 MiB)
// grows 64 -> 128 -> 256 -> 512 KiB, copying 448 KiB on the way, and a called list (CallCommands / CopyCommands)
// is where most of that growth happens (one large append). Now the buffer remembers the size of its last large
// recording and the next one starts at 5/4 of it (in 64 KiB steps, at most 64 MiB): the same records in the same
// order, only the first capacity differs. The hint table is host memory keyed by the command buffer's address
// (cmd_t fills NVNcommandBuffer's 160 bytes); a slot shared by two buffers only gives a wrong first capacity.
#pragma once
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define CMD_HINT_SLOTS 4096
#define CMD_HINT_MIN ((size_t)64 << 10)
#define CMD_HINT_MAX ((size_t)64 << 20)
static _Atomic uintptr_t g_cmd_hint_key[CMD_HINT_SLOTS];
static _Atomic size_t g_cmd_hint_size[CMD_HINT_SLOTS];
static _Atomic uint64_t g_cmd_hint_used, g_cmd_hint_grows;   // first capacities taken from a hint; reallocs after a first capacity
static _Atomic int g_cmd_hint_on = -1;
static unsigned cmd_hint_slot(const void *cb) { return (unsigned)(((uintptr_t)cb >> 5) * 0x9E3779B1u >> 20) % CMD_HINT_SLOTS; }
static int cmd_hint_on(void) {
    int v = atomic_load_explicit(&g_cmd_hint_on, memory_order_relaxed);
    if (v < 0) {
        const char *e = getenv("TOTK_CMD_SIZE_HINT");
        int want = e && *e == '1', expected = -1;
        atomic_compare_exchange_strong(&g_cmd_hint_on, &expected, want);
        v = atomic_load_explicit(&g_cmd_hint_on, memory_order_relaxed);
    }
    return v;
}
static void cmd_hint_note(const void *cb, size_t used) {   // a large recording of cb became its handle: its size
    if (!cmd_hint_on()) return;
    unsigned i = cmd_hint_slot(cb);
    atomic_store_explicit(&g_cmd_hint_size[i], used, memory_order_relaxed);
    atomic_store_explicit(&g_cmd_hint_key[i], (uintptr_t)cb, memory_order_relaxed);
}
static size_t cmd_hint_cap(const void *cb, size_t need) {   // the first capacity of cb's new host buffer (need: this first reserve)
    size_t cap = CMD_HINT_MIN;
    if (cmd_hint_on()) {
        unsigned i = cmd_hint_slot(cb);
        if (atomic_load_explicit(&g_cmd_hint_key[i], memory_order_relaxed) == (uintptr_t)cb) {
            size_t h = atomic_load_explicit(&g_cmd_hint_size[i], memory_order_relaxed);
            if (h > CMD_HINT_MAX) h = CMD_HINT_MAX;
            h += h / 4;
            h = (h + CMD_HINT_MIN - 1) & ~(CMD_HINT_MIN - 1);
            if (h > cap) { cap = h; atomic_fetch_add_explicit(&g_cmd_hint_used, 1, memory_order_relaxed); }
        }
    }
    while (need > cap) cap *= 2;
    return cap;
}
