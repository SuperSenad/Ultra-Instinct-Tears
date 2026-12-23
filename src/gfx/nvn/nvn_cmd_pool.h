// [UIT 0555] TOTK_CMD_BUF_POOL (on; 0 = off, malloc and free each time as before): the large host buffers command lists
// are recorded into are used again instead of given back to the heap. A recording of 32 KiB or more becomes its handle
// without a copy (0385), so its buffer leaves with it and the next recording starts a new one, doubled as it fills: in
// Lookout Landing ~3 MiB and ~12 growths a frame. Windows' heap takes blocks that large from the system and gives them
// back at free, so every one of them was fresh memory: a page fault (and a cleared page) for each 4 KiB first written,
// on the game's threads, inside the copies of called lists.
// Blocks are plain malloc blocks of a power of two from 64 KiB to 64 MiB, kept in one list per size, the last one given
// back first (still in the caches); at most CMD_POOL_MAX bytes are kept, the rest is freed. free() stays correct for any
// of them. What is recorded is the same either way.
#pragma once
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CMD_POOL_LO 16   // 64 KiB
#define CMD_POOL_HI 26   // 64 MiB
#define CMD_POOL_MAX ((size_t)96 << 20)
typedef struct cmd_pool_blk { struct cmd_pool_blk *next; } cmd_pool_blk;
static cmd_pool_blk *g_cmd_pool[CMD_POOL_HI + 1];   // g_cmd_pool_mu
static size_t g_cmd_pool_bytes;                     // g_cmd_pool_mu
static pthread_mutex_t g_cmd_pool_mu = PTHREAD_MUTEX_INITIALIZER;   // nothing else is locked while it is held
static _Atomic uint64_t g_cmd_pool_hit, g_cmd_pool_miss;
static _Atomic int g_cmd_pool_on = -1;

static int cmd_pool_on(void) {
    int v = atomic_load_explicit(&g_cmd_pool_on, memory_order_relaxed);
    if (v < 0) {
        const char *e = getenv("TOTK_CMD_BUF_POOL");
        int want = !(e && *e == '0'), expected = -1;
        atomic_compare_exchange_strong(&g_cmd_pool_on, &expected, want);
        v = atomic_load_explicit(&g_cmd_pool_on, memory_order_relaxed);
    }
    return v;
}
static int cmd_pool_up(size_t n) { int k = CMD_POOL_LO; while (k <= CMD_POOL_HI && ((size_t)1 << k) < n) k++; return k; }   // smallest size that holds n
static int cmd_pool_exact(size_t n) { int k = cmd_pool_up(n); return k <= CMD_POOL_HI && ((size_t)1 << k) == n ? k : -1; }

// A block of at least *cap bytes; *cap: its size. NULL: no memory.
static uint8_t *cmd_pool_get(size_t *cap) {
    int k = cmd_pool_on() ? cmd_pool_up(*cap) : CMD_POOL_HI + 1;
    if (k > CMD_POOL_HI) return malloc(*cap);
    *cap = (size_t)1 << k;
    pthread_mutex_lock(&g_cmd_pool_mu);
    cmd_pool_blk *b = g_cmd_pool[k];
    if (b) { g_cmd_pool[k] = b->next; g_cmd_pool_bytes -= *cap; }
    pthread_mutex_unlock(&g_cmd_pool_mu);
    atomic_fetch_add_explicit(b ? &g_cmd_pool_hit : &g_cmd_pool_miss, 1, memory_order_relaxed);
    return b ? (uint8_t *)b : malloc(*cap);
}
// Gives back a malloc block of n usable bytes (malloc_size: exactly what was asked for on Windows).
static void cmd_pool_put(void *p, size_t n) {
    int k = p && cmd_pool_on() ? cmd_pool_exact(n) : -1;
    if (k >= 0) {
        pthread_mutex_lock(&g_cmd_pool_mu);
        int keep = g_cmd_pool_bytes + n <= CMD_POOL_MAX;
        if (keep) { cmd_pool_blk *b = p; b->next = g_cmd_pool[k]; g_cmd_pool[k] = b; g_cmd_pool_bytes += n; }
        pthread_mutex_unlock(&g_cmd_pool_mu);
        if (keep) return;
    }
    free(p);
}
// realloc's job for a recording buffer: `used` bytes of old (oldcap bytes, NULL: none) kept, room for *cap.
static uint8_t *cmd_pool_grow(uint8_t *old, size_t oldcap, size_t used, size_t *cap) {
    if (!cmd_pool_on()) return realloc(old, *cap);
    uint8_t *b = cmd_pool_get(cap);
    if (b && old) { memcpy(b, old, used); cmd_pool_put(old, oldcap); }
    return b;
}
