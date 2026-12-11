// [UIT 0523] Lock holders (src/gfx/vkb_lkhold.h): take / give / last, the hold time, the site's base name, and the
// attribution backend_vk.c logs: a thread that waited for a real reader-writer lock finds the writer that held it
// (site, thread, hold time) in `last`. Broken variant must fail: a release that does not record the last writer.
//   cc -O2 -pthread -Isrc/gfx tools/tests/test_lkhold.c -o /tmp/lkhold && /tmp/lkhold
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include "vkb_lkhold.h"

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static uint64_t give_broken(vkb_lkhold *h, uint64_t t, const char **site) {   // forgets the last writer
    uint64_t held = t && h->cur.t0 && t > h->cur.t0 ? t - h->cur.t0 : 0;
    if (site) *site = h->cur.site;
    h->cur.site = NULL;
    return held;
}
static pthread_rwlock_t g_rw = PTHREAD_RWLOCK_INITIALIZER;
static vkb_lkhold g_h;
static uint64_t (*g_give)(vkb_lkhold *, uint64_t, const char **);
static volatile int g_holding;
static void *writer(void *a) {
    (void)a;
    pthread_rwlock_wrlock(&g_rw);
    vkb_lkhold_take(&g_h, &g_rw, "src/gfx/backend_vk.c:4242", 77, 3, now_ns());
    g_holding = 1;
    usleep(30000);
    g_give(&g_h, now_ns(), NULL);
    pthread_rwlock_unlock(&g_rw);
    return NULL;
}
// 1: the waiter attributes its wait to the writer (site, thread, held >= 25 ms, released during the wait)
static int attributed(int reader) {
    g_h = (vkb_lkhold){0};
    g_holding = 0;
    pthread_t t;
    pthread_create(&t, NULL, writer, NULL);
    while (!g_holding) usleep(100);
    uint64_t t0 = now_ns();
    if (reader) pthread_rwlock_rdlock(&g_rw); else pthread_rwlock_wrlock(&g_rw);
    uint64_t t1 = now_ns();
    vkb_lkhold_seen s;
    vkb_lkhold_last(&g_h, &s);
    pthread_rwlock_unlock(&g_rw);
    pthread_join(t, NULL);
    return t1 - t0 >= 20000000ull && s.site && s.t1 >= t0 && s.tid == 77 && s.worker == 3 && s.t1 - s.t0 >= 25000000ull &&
           !strcmp(vkb_lkhold_base(s.site), "backend_vk.c:4242");
}
int main(void) {
    int fails = 0;
    vkb_lkhold h = {0};
    int lk;
    vkb_lkhold_take(&h, &lk, "a/b\\c.c:7", 5, 1, 1000);
    if (h.lock != &lk || !h.cur.site || h.cur.t1) { puts("FAIL: take"); fails++; }
    const char *site = NULL;
    uint64_t held = vkb_lkhold_give(&h, 6000, &site);
    if (held != 5000 || !site || strcmp(vkb_lkhold_base(site), "c.c:7")) { puts("FAIL: give (hold time, site)"); fails++; }
    vkb_lkhold_seen s; vkb_lkhold_last(&h, &s);
    if (s.t0 != 1000 || s.t1 != 6000 || s.tid != 5 || h.cur.site) { puts("FAIL: last after give"); fails++; }
    vkb_lkhold_take(&h, &lk, "x.c:1", 5, 1, 0);   // logging off: no time
    if (vkb_lkhold_give(&h, 0, NULL) != 0) { puts("FAIL: unknown times give 0"); fails++; }
    if (strcmp(vkb_lkhold_base(NULL), "?")) { puts("FAIL: base of NULL"); fails++; }
    g_give = vkb_lkhold_give;
    if (!attributed(0)) { puts("FAIL: a writer that waited was not attributed"); fails++; }
    if (!attributed(1)) { puts("FAIL: a reader that waited was not attributed"); fails++; }
    g_give = give_broken;
    if (attributed(0)) { puts("FAIL: the no-last-writer variant was not caught"); fails++; }
    puts(fails ? "FAILURES" : "ok");
    return fails != 0;
}
