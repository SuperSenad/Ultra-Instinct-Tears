// [UIT 0523] The writer holding a reader-writer lock, and the last one that released it (backend_vk.c lock holder
// log). Written only by the thread holding the lock for writing; read by a thread that has just taken the lock (for
// reading or writing), so the lock's own release / acquire orders them and no atomics are needed.
#pragma once
#include <stdint.h>
#include <string.h>

typedef struct { const char *site; uint32_t tid; int worker; uint64_t t0, t1; } vkb_lkhold_seen;   // t1: released (0: holding)
typedef struct { const void *lock; vkb_lkhold_seen cur, last; } vkb_lkhold;

static inline void vkb_lkhold_take(vkb_lkhold *h, const void *lock, const char *site, uint32_t tid, int worker, uint64_t t) {
    h->lock = lock;
    h->cur = (vkb_lkhold_seen){site, tid, worker, t, 0};
}
// Released at t: how long it was held (0 when either time is unknown); *site the holder's site
static inline uint64_t vkb_lkhold_give(vkb_lkhold *h, uint64_t t, const char **site) {
    uint64_t held = t && h->cur.t0 && t > h->cur.t0 ? t - h->cur.t0 : 0;
    if (site) *site = h->cur.site;
    h->last = h->cur;
    h->last.t1 = t;
    h->cur.site = NULL;
    return held;
}
static inline void vkb_lkhold_last(const vkb_lkhold *h, vkb_lkhold_seen *out) { *out = h->last; }
static inline const char *vkb_lkhold_base(const char *site) {   // "src/gfx/backend_vk.c:123" -> "backend_vk.c:123"
    if (!site) return "?";
    const char *b = site;
    for (const char *p = site; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}
