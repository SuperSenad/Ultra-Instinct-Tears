// [UIT 0522] Batched event counters: a thread counts in a plain per-thread value and adds it to the shared atomic total
// once it reaches VKB_BCNT_BATCH (and at vkb_bcnt_flush). The CPU profile of test build 15 (diag/profile-bench1.txt,
// standing benchmark) put 1.80% of all running samples on one line, backend_vk.c:1252: vkb_pool_addr's cache hit,
// whose only locked instruction is the statistics counter (lock incq, one per pool lookup: ~84,000 a frame). The
// lookup itself (ptc_find, line 1251) was 0.24%. The log line that reads the totals averages hundreds of frames, so a
// batch of 256 per thread changes nothing it shows. Pure logic: tools/tests/test_bcnt.c.
#ifndef VKB_BCNT_H
#define VKB_BCNT_H
#include <stdint.h>

#define VKB_BCNT_BATCH 256u
typedef struct { uint32_t n; } vkb_bcnt_local;

static inline void vkb_bcnt_flush(vkb_bcnt_local *l, uint64_t *total) {
    if (l->n) { __atomic_fetch_add(total, l->n, __ATOMIC_RELAXED); l->n = 0; }
}
static inline void vkb_bcnt_add(vkb_bcnt_local *l, uint64_t *total) {
    if (++l->n >= VKB_BCNT_BATCH) vkb_bcnt_flush(l, total);
}
#endif
