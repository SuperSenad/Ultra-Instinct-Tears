// [UIT 0557] TOTK_VK_POOL_L2 (on; 0 = off, as before): a second, larger per-thread table behind vkb_pool_tcache.h's eight
// pools. In Lookout Landing a submission reads from about 50 memory pools, so eight entries kept replacing each other
// and ~10,000 lookups a frame took the pool table's reader lock; and vkb_pool_extent (how far the pool behind a storage
// buffer's pointer reaches) took it every time, several times a draw. Readers do not wait for each other, but each take
// and release moves the lock's one cache line between the cores that record (as in UIT 0546).
//   pools: by the 64 KiB step an address is in; the entry is ptc_read's and holds under the same conditions (this
//          submission, this pool table generation, the whole range inside the pool)
//   ends:  vkb_pool_extent's answer for an address, valid for the pool table generation it was made in
// Pure logic, one table per thread: tools/tests/test_pool_l2.c.
#ifndef VKB_POOL_L2_H
#define VKB_POOL_L2_H
#include <stdint.h>
#include "vkb_pool_tcache.h"

enum { PL2_N = 256, PL2_STEP = 16 };
typedef struct { ptc_read r[PL2_N]; struct { uint64_t addr, gen, best; } e[PL2_N]; } pl2_t;   // gen 0: empty (the table's starts at 1)
static inline unsigned pl2_slot(uint64_t a) { return (unsigned)(((a >> PL2_STEP) * 0x9E3779B97F4A7C15ull) >> 56); }   // 256 = 2^8
static inline unsigned pl2_eslot(uint64_t a) { return (unsigned)(((a >> 4) * 0x9E3779B97F4A7C15ull) >> 56); }
static inline const ptc_read *pl2_find(const pl2_t *t, uint64_t addr, uint64_t len, uint64_t sub, uint64_t gen) {
    const ptc_read *r = &t->r[pl2_slot(addr)];
    return r->gen == gen && r->sub == sub && gen && addr >= r->lo && addr + len <= r->hi && addr + len >= addr ? r : 0;
}
static inline void pl2_put(pl2_t *t, uint64_t addr, const ptc_read *r) { t->r[pl2_slot(addr)] = *r; }
static inline int pl2_end(const pl2_t *t, uint64_t addr, uint64_t gen, uint64_t *best) {
    unsigned i = pl2_eslot(addr);
    if (!gen || t->e[i].gen != gen || t->e[i].addr != addr) return 0;
    *best = t->e[i].best;
    return 1;
}
static inline void pl2_end_put(pl2_t *t, uint64_t addr, uint64_t gen, uint64_t best) {
    unsigned i = pl2_eslot(addr);
    t->e[i].addr = addr; t->e[i].gen = gen; t->e[i].best = best;
}
#endif
