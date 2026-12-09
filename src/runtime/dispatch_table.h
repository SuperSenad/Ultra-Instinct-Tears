// [UIT 0528] One table for indirect calls (TOTK_DISPATCH_TABLE; default on, =0 turns it off).
//
// One 32-bit slot per possible function start (every 4 bytes) from the lowest to the highest lifted function of all
// modules: 0 = not called yet, else 1 + the host function's address minus the lowest host address a slot can hold
// (the game's lifted functions and the runtime's host-call wrappers are all in the one executable, so the offset fits
// in 32 bits; ftab_init refuses otherwise). rt_dispatch finds a lifted function with one load and an add, shared by
// every thread, instead of a per-thread direct-mapped cache of 4096 entries that let functions evict each other.
// A slot is filled by dispatch_slow the first time any thread calls the address, with the value every thread would
// compute (the same lookup), through a relaxed atomic 32-bit store: a reader sees 0 (and takes the slow path, which
// gives the same function) or the whole value, never part of one. Slots are never changed after that (an address's
// function never changes: dispatch.c caches overrides the same way). The memory is reserved zeroed and only the
// touched pages become real memory (at most 48M slots, 192 MiB reserved; a wider span leaves the table off).
// tools/tests/test_dispatch_table.c tests it (8 threads, against a search).
#ifndef UIT_DISPATCH_TABLE_H
#define UIT_DISPATCH_TABLE_H
#include <stdint.h>
#include <stdlib.h>

typedef void (*FtFn)(struct Cpu *);
typedef struct { uint64_t lo, n; uintptr_t base; uint32_t *slot; } FnPtrTable;

// lo, hi: the first and last guest function address; fmin, fmax: the lowest and highest host address a slot may hold
static inline int ftab_init(FnPtrTable *t, uint64_t lo, uint64_t hi, uintptr_t fmin, uintptr_t fmax) {
    t->lo = lo; t->n = 0; t->base = fmin; t->slot = NULL;
    if (hi < lo || (hi - lo) / 4 + 1 > 0x3000000ull || fmax < fmin || fmax - fmin >= 0xffffffffull) return 0;
    uint64_t n = (hi - lo) / 4 + 1;
    uint32_t *s = (uint32_t *)calloc(n, sizeof(uint32_t));
    if (!s) return 0;
    t->n = n;
    t->slot = s;
    return 1;
}
// The function at guest address a, or NULL (not called yet, outside the table, not a multiple of 4 from lo, or no table)
static inline __attribute__((always_inline)) FtFn ftab_get(const FnPtrTable *t, uint64_t a) {
    uint64_t d = a - t->lo;
    d = d >> 2 | d << 62;   // (a rotate: an address that is not a multiple of 4 from lo becomes huge, so one compare)
    if (d >= t->n) return 0;   // (n is 0 without a table)
    uint32_t v = __atomic_load_n(&t->slot[d], __ATOMIC_RELAXED);
    return v ? (FtFn)(t->base + (v - 1)) : 0;
}
// Remembers f for a; 0 if a has no slot or f is outside the range (the caller then uses its own cache)
static inline int ftab_put(FnPtrTable *t, uint64_t a, FtFn f) {
    uint64_t d = a - t->lo;
    d = d >> 2 | d << 62;
    uintptr_t p = (uintptr_t)f;
    if (d >= t->n || p < t->base || p - t->base >= 0xffffffffull) return 0;
    __atomic_store_n(&t->slot[d], (uint32_t)(p - t->base + 1), __ATOMIC_RELAXED);
    return 1;
}
#endif
