// [UIT 0522] Batched counters (src/gfx/vkb_bcnt.h): totals are exact once every thread has flushed, each event is
// counted once, and the shared total is written at most once per VKB_BCNT_BATCH events (plus the final flush).
// Broken variants must fail: no flush at the end of a chunk (the counts below a batch are missing), and a flush that
// does not clear the local count (counted twice).
//   cc -O2 -pthread -Isrc/gfx tools/tests/test_bcnt.c -o /tmp/bcnt && /tmp/bcnt
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include "vkb_bcnt.h"

enum { THREADS = 8, CHUNKS = 37, PER_CHUNK = 1003 };
static uint64_t g_total;
static uint64_t g_writes;   // shared-total writes (atomic adds), all threads
static int g_mode;          // 0 the header, 1 broken: no flush at chunk end, 2 broken: flush keeps the local count

static void flush_counted(vkb_bcnt_local *l) {
    if (g_mode == 2) { if (l->n) { __atomic_fetch_add(&g_total, l->n, __ATOMIC_RELAXED); __atomic_fetch_add(&g_writes, 1, __ATOMIC_RELAXED); } return; }
    if (l->n) __atomic_fetch_add(&g_writes, 1, __ATOMIC_RELAXED);
    vkb_bcnt_flush(l, &g_total);
}
static void *worker(void *arg) {
    (void)arg;
    vkb_bcnt_local l = {0};
    for (int c = 0; c < CHUNKS; c++) {
        for (int i = 0; i < PER_CHUNK; i++) {
            if (l.n + 1 >= VKB_BCNT_BATCH) { __atomic_fetch_add(&g_writes, 1, __ATOMIC_RELAXED); }
            if (g_mode == 2 && l.n + 1 >= VKB_BCNT_BATCH) { ++l.n; flush_counted(&l); l.n = 0; continue; }
            vkb_bcnt_add(&l, &g_total);
        }
        if (g_mode != 1) flush_counted(&l);   // mt_record's end (ptc_flush)
    }
    return NULL;
}
static int run(int mode) {
    g_mode = mode; g_total = 0; g_writes = 0;
    pthread_t t[THREADS];
    for (int i = 0; i < THREADS; i++) pthread_create(&t[i], NULL, worker, NULL);
    for (int i = 0; i < THREADS; i++) pthread_join(t[i], NULL);
    uint64_t want = (uint64_t)THREADS * CHUNKS * PER_CHUNK;
    uint64_t max_writes = (uint64_t)THREADS * CHUNKS * (PER_CHUNK / VKB_BCNT_BATCH + 2);
    int ok = g_total == want && g_writes <= max_writes;
    printf("%-34s total %llu (want %llu), shared writes %llu (at most %llu; %llu events): %s\n",
           mode == 0 ? "vkb_bcnt.h" : mode == 1 ? "broken: no flush at chunk end" : "broken: flush keeps the count",
           (unsigned long long)g_total, (unsigned long long)want, (unsigned long long)g_writes,
           (unsigned long long)max_writes, (unsigned long long)want, ok ? "exact" : "WRONG");
    return ok;
}
int main(void) {
    int fails = 0;
    // single thread, unit: below a batch nothing is shared until the flush; at the batch it is
    vkb_bcnt_local l = {0};
    uint64_t tot = 0;
    for (unsigned i = 0; i + 1 < VKB_BCNT_BATCH; i++) vkb_bcnt_add(&l, &tot);
    if (tot != 0 || l.n != VKB_BCNT_BATCH - 1) { puts("FAIL: below a batch the total stays 0"); fails++; }
    vkb_bcnt_add(&l, &tot);
    if (tot != VKB_BCNT_BATCH || l.n != 0) { puts("FAIL: the batch-th event adds the batch"); fails++; }
    vkb_bcnt_add(&l, &tot); vkb_bcnt_flush(&l, &tot); vkb_bcnt_flush(&l, &tot);
    if (tot != VKB_BCNT_BATCH + 1 || l.n != 0) { puts("FAIL: a flush adds the rest once"); fails++; }
    if (!run(0)) { puts("FAIL: the header's totals"); fails++; }
    if (run(1)) { puts("FAIL: the no-flush variant was not caught"); fails++; }
    if (run(2)) { puts("FAIL: the double-count variant was not caught"); fails++; }
    puts(fails ? "FAILURES" : "ok");
    return fails != 0;
}
