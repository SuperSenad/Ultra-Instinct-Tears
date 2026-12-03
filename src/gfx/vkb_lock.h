// Contention of the replayer's shared tables (development measurement, the per-frame log line): a lock that is taken
// at once costs nothing extra; a contended one adds its wait to its kind's total.
#pragma once
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>

enum { LK_TEXREG, LK_IMAGES, LK_POOLS, LK_COUNT };   // texture registry (vkb_draw.c), images (vkb_tex.c), memory pools (backend_vk.c)
extern _Atomic uint64_t vkb_lock_wait_ns[LK_COUNT], vkb_lock_waits[LK_COUNT];
uint64_t runtime_now_ns(void);
// Time spent in some replay steps (development measurement, the per-frame log line)
enum { PK_CREATE, PK_UPLOAD, PK_SUBMIT, PK_COUNT };   // new images (vkCreateImage + memory), uploads from game memory, queue submits
extern _Atomic uint64_t vkb_step_ns[PK_COUNT], vkb_step_n[PK_COUNT];
static inline void vkb_step_add(int kind, uint64_t t0) {
    atomic_fetch_add_explicit(&vkb_step_ns[kind], runtime_now_ns() - t0, memory_order_relaxed);
    atomic_fetch_add_explicit(&vkb_step_n[kind], 1, memory_order_relaxed);
}
static inline void vkb_lock(pthread_mutex_t *m, int kind) {
    if (!pthread_mutex_trylock(m)) return;
    uint64_t t0 = runtime_now_ns();
    pthread_mutex_lock(m);
    atomic_fetch_add_explicit(&vkb_lock_wait_ns[kind], runtime_now_ns() - t0, memory_order_relaxed);
    atomic_fetch_add_explicit(&vkb_lock_waits[kind], 1, memory_order_relaxed);
}

// A reader-writer lock for the tables the recording threads read for every draw (pools, the texture registry): readers
// do not exclude each other. Windows SRWLOCK (pointer-sized, zero = unlocked); backend_vk.c implements it.
typedef struct { void *opaque; } vkb_rw;
// [UIT 0523] Each taker names its call site (file:line): a wait of TOTK_VK_LOCK_LOG_MS (5) or more logs the waiter's
// site and the writer holding the lock then (site, thread, held so far), and a writer that held it that long logs its
// own site and time at release (the first 64 lines of each). Readers are not tracked (they take it for every draw):
// a writer that waited on readers says so.
#define VKB_SITE_S2(x) #x
#define VKB_SITE_S(x) VKB_SITE_S2(x)
#define VKB_SITE __FILE__ ":" VKB_SITE_S(__LINE__)
void vkb_rw_read_at(vkb_rw *l, int kind, const char *site);
void vkb_rw_read_end(vkb_rw *l);
void vkb_rw_write_at(vkb_rw *l, int kind, const char *site);
void vkb_rw_write_end(vkb_rw *l);
#define vkb_rw_read(l, kind) vkb_rw_read_at((l), (kind), VKB_SITE)
#define vkb_rw_write(l, kind) vkb_rw_write_at((l), (kind), VKB_SITE)

// Counters the recording threads bump per draw (the per-frame log lines): one cache line per recording thread, summed
// when read, so that threads do not contend for one counter.
#define VKB_MAXREC 8   // recording threads at most (vkb_mt.c), the translation thread included
typedef struct { uint64_t v; char pad[56]; } vkb_cnt[VKB_MAXREC];
int vkb_worker(void);   // vkb_mt.c: this thread's recording index (0: the translation thread, or any other thread)
static inline void vkb_cnt_add(vkb_cnt c, uint64_t n) { c[vkb_worker()].v += n; }
static inline uint64_t vkb_cnt_sum(const vkb_cnt c) { uint64_t s = 0; for (int i = 0; i < VKB_MAXREC; i++) s += c[i].v; return s; }
