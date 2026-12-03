// [UIT 0518] Uniform updates inside a pass without ending it (TOTK_VK_UB_OVERLAY, on by default; =0 as before).
// The idea and the rules come from totk-pc-recomp's TOTK_UB_OVERLAY / TOTK_UB_OVERLAY_OUT (runtime/vk_exec_draw.c,
// "UpdateUniformBuffer inside a pass", and the flush in runtime/vk_exec.c barrier_to), MIT License,
// Copyright (c) 2026 Valiantsin Dzerakh (see NOTICE). Written anew for this backend: several recording threads record
// one submission at once here, so the overlays are kept by position in the submission (vkb_seq) instead of as one list
// in replay order, and are made by whoever walks the submission in order (the walk, or the one recording thread).
//
// nvnCommandBufferUpdateUniformBuffer writes a few hundred bytes of constants between draws. Replayed as
// vkCmdUpdateBuffer it cannot be inside a render pass, so every update ended the pass, recorded a full barrier, the
// update and another full barrier, and the next draw began a new pass (66 such pass ends a frame in a user's log of
// 2026-12-02). Here the update's bytes go into upload memory (an overlay), later uniform and read-only storage bindings
// that the overlay covers whole read those bytes, and the copies into the real buffers wait (pending, per recording
// thread) for the next pass end of any other kind, the end of the chunk or of the submission, behind one barrier
// before and one after. Rules, so that every draw reads the bytes it read before:
// - A binding is served from an overlay only when the newest overlay at or before its position that overlaps it covers
//   it whole, and no other GPU write (a copy, a storage store, an update taken the old way) touched it in between.
// - Anything else that would read or write pending bytes (a binding not served, vertex and index data, storage
//   buffers) first ends the pass and copies the pending overlays into their buffers, then reads memory as before.
// - Full lists, updates over 64 KiB or not 4-byte aligned: the old way.
// This header is the bookkeeping only (no Vulkan), so tools/tests/test_ubov.c can check it against the old way.
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

enum {
    UBOV_MAX = 4096,      // overlays per submission
    UBOV_SHIFT = 10,      // 1 KiB granules for the index
    UBOV_BUCKETS = 4096,  // hash buckets of granules
    UBOV_NODES = 32768,   // granule entries per submission
    UBOV_MAXG = 65,       // granules one overlay may cover (64 KiB + an unaligned end)
    UBOV_FMAX = 2048,     // other GPU writes kept (only those over an overlay)
    UBOV_CHAIN = 96,      // granule entries looked at per granule before a lookup gives up (served the old way)
    UBOV_BIG = 64 << 10,  // a range larger than this is checked against every overlay instead of the index
};
enum { UBOV_NONE, UBOV_HIT, UBOV_MISS };   // no overlay touches it / served from one / touched, not served

typedef struct { uint64_t lo, hi, at, buf, off; } ubov_ent;   // buf/off: where its bytes are (opaque to this header)
typedef struct { uint64_t g; uint32_t ent; int32_t next; } ubov_node;
typedef struct { uint64_t lo, hi, at; } ubov_fw;
typedef struct {
    ubov_ent e[UBOV_MAX];            // in position order
    _Atomic uint32_t n;              // published count (one writer: the walk or the one recording thread)
    ubov_node nd[UBOV_NODES];
    uint32_t nn;
    _Atomic int32_t head[UBOV_BUCKETS];
    ubov_fw f[UBOV_FMAX];
    _Atomic uint32_t nf;
    _Atomic uint64_t f_full_at;      // the first other write that did not fit: everything after it is not served
    _Atomic uint64_t lo, hi;         // the span of the overlays
} ubov_list;

static inline void ubov_reset(ubov_list *L) {
    atomic_store_explicit(&L->n, 0, memory_order_relaxed);
    L->nn = 0;
    for (int i = 0; i < UBOV_BUCKETS; i++) atomic_store_explicit(&L->head[i], -1, memory_order_relaxed);
    atomic_store_explicit(&L->nf, 0, memory_order_relaxed);
    atomic_store_explicit(&L->f_full_at, UINT64_MAX, memory_order_relaxed);
    atomic_store_explicit(&L->lo, UINT64_MAX, memory_order_relaxed);
    atomic_store_explicit(&L->hi, 0, memory_order_release);
}
static inline uint32_t ubov_bucket(uint64_t g) { return (uint32_t)((g * 0x9E3779B97F4A7C15ull) >> 52) & (UBOV_BUCKETS - 1); }
static inline int ubov_overlaps(uint64_t lo, uint64_t hi, uint64_t a, uint64_t b) { return lo < b && a < hi; }

// The writer: an update of [lo, lo+n) at position at whose bytes are at (buf, off). Its index, or -1 (the old way).
static inline int ubov_add(ubov_list *L, uint64_t lo, uint64_t n, uint64_t at, uint64_t buf, uint64_t off) {
    uint32_t k = atomic_load_explicit(&L->n, memory_order_relaxed);
    if (!n || n > 65536 || k >= UBOV_MAX) return -1;
    if (k && L->e[k - 1].at > at) return -1;   // positions only grow
    uint64_t hi = lo + n, g0 = lo >> UBOV_SHIFT, g1 = (hi - 1) >> UBOV_SHIFT;
    if (g1 - g0 + 1 > UBOV_MAXG || L->nn + (g1 - g0 + 1) > UBOV_NODES) return -1;
    L->e[k] = (ubov_ent){lo, hi, at, buf, off};
    for (uint64_t g = g0; g <= g1; g++) {
        uint32_t b = ubov_bucket(g), j = L->nn++;
        L->nd[j] = (ubov_node){g, k, atomic_load_explicit(&L->head[b], memory_order_relaxed)};
        atomic_store_explicit(&L->head[b], (int32_t)j, memory_order_release);
    }
    if (lo < atomic_load_explicit(&L->lo, memory_order_relaxed)) atomic_store_explicit(&L->lo, lo, memory_order_release);
    if (hi > atomic_load_explicit(&L->hi, memory_order_relaxed)) atomic_store_explicit(&L->hi, hi, memory_order_release);
    atomic_store_explicit(&L->n, k + 1, memory_order_release);
    return (int)k;
}
// The overlay made for the update at position at (the recording thread of its chunk), or -1.
static inline int ubov_at(const ubov_list *L, uint64_t at, uint64_t lo, uint64_t n) {
    uint32_t a = 0, b = atomic_load_explicit(&L->n, memory_order_acquire);
    while (a < b) { uint32_t m = (a + b) / 2; if (L->e[m].at < at) a = m + 1; else b = m; }
    return a < atomic_load_explicit(&L->n, memory_order_acquire) && L->e[a].at == at && L->e[a].lo == lo && L->e[a].hi == lo + n ? (int)a : -1;
}
// The newest overlay at or before seq overlapping [a, a+sz): its index, -1 none, -2 gave up (treated as touched).
static inline int ubov_newest(const ubov_list *L, uint64_t a, uint64_t sz, uint64_t seq) {
    uint64_t b = a + sz;
    if (!sz || a >= atomic_load_explicit(&L->hi, memory_order_acquire) || b <= atomic_load_explicit(&L->lo, memory_order_acquire)) return -1;
    int best = -1;
    if (sz > UBOV_BIG) {
        uint32_t n = atomic_load_explicit(&L->n, memory_order_acquire);
        for (uint32_t i = n; i-- > 0;)
            if (L->e[i].at <= seq && ubov_overlaps(L->e[i].lo, L->e[i].hi, a, b)) return (int)i;   // position order: the first is the newest
        return -1;
    }
    for (uint64_t g = a >> UBOV_SHIFT, g1 = (b - 1) >> UBOV_SHIFT; g <= g1; g++) {
        int looked = 0;
        for (int32_t j = atomic_load_explicit(&L->head[ubov_bucket(g)], memory_order_acquire); j >= 0; j = L->nd[j].next) {
            if (++looked > UBOV_CHAIN) return -2;
            const ubov_node *d = &L->nd[j];
            if (d->g != g) continue;
            const ubov_ent *e = &L->e[d->ent];
            if (e->at > seq || !ubov_overlaps(e->lo, e->hi, a, b)) continue;
            if (best < 0 || e->at > L->e[best].at) best = (int)d->ent;
            break;   // newest first: the rest of this granule is older
        }
    }
    return best;
}
// What a read of [a, a+sz) at position seq gets: UBOV_NONE, UBOV_HIT (*ent: the overlay), UBOV_MISS.
static inline int ubov_find(const ubov_list *L, uint64_t a, uint64_t sz, uint64_t seq, int *ent) {
    int k = ubov_newest(L, a, sz, seq);
    if (k == -1) return UBOV_NONE;
    if (k < 0) return UBOV_MISS;
    const ubov_ent *e = &L->e[k];
    if (!(e->lo <= a && a + sz <= e->hi)) return UBOV_MISS;
    uint64_t ff = atomic_load_explicit(&L->f_full_at, memory_order_acquire);
    if (ff <= seq && ff > e->at) return UBOV_MISS;
    uint32_t nf = atomic_load_explicit(&L->nf, memory_order_acquire);
    for (uint32_t i = 0; i < nf; i++)
        if (L->f[i].at > e->at && L->f[i].at <= seq && ubov_overlaps(L->f[i].lo, L->f[i].hi, a, a + sz)) return UBOV_MISS;
    if (ent) *ent = k;
    return UBOV_HIT;
}
// The writer: another kind of GPU write (or an update taken the old way) to [lo, lo+len) at position at. Kept only
// when it touches an overlay made before it (later overlays are newer than it anyway).
static inline void ubov_foreign(ubov_list *L, uint64_t lo, uint64_t len, uint64_t at) {
    if (!len || !atomic_load_explicit(&L->n, memory_order_relaxed)) return;
    if (ubov_newest(L, lo, len, at) == -1) return;
    uint32_t k = atomic_load_explicit(&L->nf, memory_order_relaxed);
    if (k >= UBOV_FMAX) {
        if (at < atomic_load_explicit(&L->f_full_at, memory_order_relaxed)) atomic_store_explicit(&L->f_full_at, at, memory_order_release);
        return;
    }
    L->f[k] = (ubov_fw){lo, lo + len, at};
    atomic_store_explicit(&L->nf, k + 1, memory_order_release);
}

// Pending copies of one recording thread (overlays not yet copied into their buffers).
enum { UBOV_PEND = 1024 };
typedef struct { int n; uint64_t lo, hi; int ent[UBOV_PEND]; } ubov_pend;
static inline void ubov_pend_clear(ubov_pend *p) { p->n = 0; p->lo = UINT64_MAX; p->hi = 0; }
static inline int ubov_pend_add(ubov_pend *p, const ubov_list *L, int k) {
    if (p->n >= UBOV_PEND) return 0;
    if (!p->n) { p->lo = UINT64_MAX; p->hi = 0; }
    p->ent[p->n++] = k;
    if (L->e[k].lo < p->lo) p->lo = L->e[k].lo;
    if (L->e[k].hi > p->hi) p->hi = L->e[k].hi;
    return 1;
}
static inline int ubov_pend_overlap(const ubov_pend *p, const ubov_list *L, uint64_t a, uint64_t sz) {
    if (!p->n || !sz || !ubov_overlaps(p->lo, p->hi, a, a + sz)) return 0;
    for (int i = 0; i < p->n; i++) if (ubov_overlaps(L->e[p->ent[i]].lo, L->e[p->ent[i]].hi, a, a + sz)) return 1;
    return 0;
}
// [UIT 0520] Whether pending entry i needs no copy: a later pending entry covers it whole, so its bytes end up as that
// one's (the copies run in order, and nothing else writes pending bytes before they are copied: a reader or writer of
// them copies them first). Looked for in short lists only (UBOV_COVER_MAX), else every one is copied.
enum { UBOV_COVER_MAX = 64 };
static inline int ubov_pend_covered(const ubov_pend *p, const ubov_list *L, int i) {
    if (p->n > UBOV_COVER_MAX) return 0;
    const ubov_ent *e = &L->e[p->ent[i]];
    for (int j = i + 1; j < p->n; j++) {
        const ubov_ent *o = &L->e[p->ent[j]];
        if (o->lo <= e->lo && e->hi <= o->hi) return 1;
    }
    return 0;
}
