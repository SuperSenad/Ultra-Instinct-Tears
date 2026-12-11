// [UIT 0472] TOTK_WAIT_CHAIN (launcher: Advanced > Developer tools > Profiling > Wait chain from each present; off by default):
// which chain of game threads each frame waited through, walked back from its present.
// Every blocking wait of a game thread that another game thread ended (a signal, an unlock, an exit, or handing over a
// virtual core) is kept in the waiting thread's ring with: when it began and ended, the guest address it waited from
// (the return address of its last system call), what it waited on, which thread ended it, when, and from which guest
// address. At each present the frame thread's path is walked back (wc_walk): its last such wait in the frame, then the
// thread that ended it, from the moment of the signal: its last wait ended before that, and so on (WC_DEPTH links at
// most, never before the previous present). Each link is "thread A waited W ms at address X for thread B (which
// signalled from address Y), then ran R ms". Paths with the same threads and addresses are added together; every
// 300 frames the most common ones are logged with their average times. Addresses and times only.
// The idea of a wait / signal chain recorder walked back from present comes from the Triforce project's notes;
// written anew for threads.c. Logic only (no locks: the caller holds G): tools/tests/test_wchain.c.
#ifndef UIT_WCHAIN_H
#define UIT_WCHAIN_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { WC_RING = 256, WC_DEPTH = 8, WC_PATHS = 32, WC_TOP = 3 };
#define WC_MIN_NS 20000ull   // shorter waits are not links (a handover in passing)
typedef struct { uint64_t t0, t1, sig, wait_lr, sig_lr, obj; uint32_t waker; uint8_t kind; } wc_ev;   // kind: 0 core, 1 mutex, 2 condvar, 3 address, 4 handle
typedef struct { wc_ev e[WC_RING]; uint32_t n; } wc_ring;
static inline void wc_put(wc_ring *r, const wc_ev *e) { r->e[r->n++ % WC_RING] = *e; }
// The last wait in r that ended at or before T and after L, ended by another thread (not h), WC_MIN_NS or longer
static inline const wc_ev *wc_last(const wc_ring *r, uint64_t T, uint64_t L, uint32_t h) {
    if (!r) return NULL;
    uint32_t m = r->n < WC_RING ? r->n : WC_RING;
    for (uint32_t i = 0; i < m; i++) {
        const wc_ev *e = &r->e[(r->n - 1 - i) % WC_RING];
        if (e->t1 <= L) break;   // older than the frame: stop (the ring is in time order per thread)
        if (e->t1 > T) continue;
        if (!e->waker || e->waker == h || e->t1 - e->t0 < WC_MIN_NS) continue;
        return e;
    }
    return NULL;
}
typedef struct { uint32_t h, waker; uint8_t kind; uint64_t wait_lr, sig_lr, wait_ns, run_ns; } wc_link;
typedef struct { int n; wc_link l[WC_DEPTH]; uint32_t tail_h; uint64_t tail_ns; } wc_path;   // tail: the last thread's run before its link (or the frame)
typedef const wc_ring *(*wc_lookup_fn)(void *ctx, uint32_t h);
static inline void wc_walk(wc_path *p, uint32_t h, uint64_t T, uint64_t L, wc_lookup_fn fn, void *ctx) {
    memset(p, 0, sizeof *p);
    while (p->n < WC_DEPTH && T > L) {
        const wc_ev *e = wc_last(fn(ctx, h), T, L, h);
        if (!e) break;
        wc_link *k = &p->l[p->n++];
        uint64_t b = e->t0 > L ? e->t0 : L;
        *k = (wc_link){h, e->waker, e->kind, e->wait_lr, e->sig_lr, e->t1 - b, T - e->t1};
        h = e->waker;
        T = e->sig && e->sig <= e->t1 ? e->sig : e->t1;
    }
    p->tail_h = h; p->tail_ns = T > L ? T - L : 0;
}
typedef struct { uint64_t key; uint32_t frames; int n; wc_link l[WC_DEPTH]; double wait_ms[WC_DEPTH], run_ms[WC_DEPTH], tail_ms; } wc_agg;
typedef struct { wc_agg a[WC_PATHS]; uint32_t frames, none, other; } wc_tab;
static inline uint64_t wc_key(const wc_path *p) {
    uint64_t k = 1469598103934665603ull ^ (uint64_t)p->n;
    for (int i = 0; i < p->n; i++) {
        const wc_link *l = &p->l[i];
        uint64_t v[4] = {l->h, l->wait_lr, l->waker, l->sig_lr};
        for (int j = 0; j < 4; j++) k = (k ^ v[j]) * 1099511628211ull;
    }
    return k ? k : 1;
}
static inline void wc_add(wc_tab *t, const wc_path *p) {
    t->frames++;
    if (!p->n) { t->none++; return; }
    uint64_t k = wc_key(p);
    wc_agg *a = NULL, *low = NULL;
    for (int i = 0; i < WC_PATHS; i++) {
        if (t->a[i].key == k) { a = &t->a[i]; break; }
        if (!low || t->a[i].frames < low->frames) low = &t->a[i];
    }
    if (!a) {
        if (low->key && low->frames > 1) { t->other++; return; }   // the table is full of paths seen more than once
        if (low->key) t->other += low->frames;
        memset(low, 0, sizeof *low); a = low; a->key = k; a->n = p->n; memcpy(a->l, p->l, sizeof a->l);
    }
    a->frames++;
    for (int i = 0; i < p->n; i++) { a->wait_ms[i] += p->l[i].wait_ns / 1e6; a->run_ms[i] += p->l[i].run_ns / 1e6; }
    a->tail_ms += p->tail_ns / 1e6;
}
static const char *const wc_kind_name[5] = {"core", "mutex", "condvar", "address", "handle"};
// the WC_TOP most common paths, one line each into o (lines separated by '\n'); returns the count
static inline int wc_fmt(const wc_tab *t, uint64_t frame, char *o, int cap) {
    int used[WC_PATHS] = {0}, nl = 0, n = 0;
    o[0] = 0;
    n += snprintf(o + n, (size_t)(cap - n), "[wait chain] through frame %llu: %u frames, %u with no cross-thread wait on the frame thread's path, %u on paths not kept",
                  (unsigned long long)frame, t->frames, t->none, t->other);
    for (int r = 0; r < WC_TOP && n < cap; r++) {
        int b = -1;
        for (int i = 0; i < WC_PATHS; i++) if (!used[i] && t->a[i].key && (b < 0 || t->a[i].frames > t->a[b].frames)) b = i;
        if (b < 0) break;
        used[b] = 1; nl++;
        const wc_agg *a = &t->a[b];
        double f = a->frames;
        n += snprintf(o + n, (size_t)(cap - n), "\n[wait chain]   path %d, %u frames (%.0f%%):", r + 1, a->frames, t->frames ? 100.0 * f / t->frames : 0.0);
        for (int i = 0; i < a->n && n < cap; i++) {
            const wc_link *l = &a->l[i];
            n += snprintf(o + n, (size_t)(cap - n), "%s h=%#x ran %.2f ms after waiting %.2f ms (%s) at %#llx for h=%#x, signalled at %#llx", i ? " <-" : "",
                          l->h, a->run_ms[i] / f, a->wait_ms[i] / f, wc_kind_name[l->kind < 5 ? l->kind : 4], (unsigned long long)l->wait_lr, l->waker,
                          (unsigned long long)l->sig_lr);
        }
        if (n < cap) n += snprintf(o + n, (size_t)(cap - n), " <- h=%#x ran %.2f ms in the frame before that", a->l[a->n - 1].waker, a->tail_ms / f);
    }
    if (n >= cap) o[cap - 1] = 0;
    return nl;
}
#endif
