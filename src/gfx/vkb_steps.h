// [UIT 0524] Step timers for one call (development measurement): the time since the last mark goes to the step named
// at each mark, so the steps add up to the time from begin to the last mark exactly (no gap, nothing counted twice).
// vkb_steps_fmt writes "name a.aa ms; name b.bb ms; ..." (ASCII, steps of 0 ns left out unless keep_zero).
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define VKB_STEPS_MAX 12
typedef struct { uint64_t t0, last, ns[VKB_STEPS_MAX]; } vkb_steps;

static inline void vkb_steps_begin(vkb_steps *s, uint64_t now) { memset(s, 0, sizeof *s); s->t0 = s->last = now; }
static inline void vkb_steps_mark(vkb_steps *s, int step, uint64_t now) {
    if (step >= 0 && step < VKB_STEPS_MAX && now > s->last) s->ns[step] += now - s->last;
    if (now > s->last) s->last = now;
}
static inline uint64_t vkb_steps_total(const vkb_steps *s) { return s->last - s->t0; }
static inline uint64_t vkb_steps_sum(const vkb_steps *s) { uint64_t t = 0; for (int i = 0; i < VKB_STEPS_MAX; i++) t += s->ns[i]; return t; }
static inline int vkb_steps_fmt(const vkb_steps *s, const char *const *names, int n, int keep_zero, char *buf, size_t cap) {
    int at = 0;
    if (cap) buf[0] = 0;
    for (int i = 0; i < n && i < VKB_STEPS_MAX; i++) {
        if (!s->ns[i] && !keep_zero) continue;
        int k = snprintf(buf + at, at < (int)cap ? cap - (size_t)at : 0, "%s%s %.2f ms", at ? "; " : "", names[i], s->ns[i] / 1e6);
        if (k < 0 || at + k >= (int)cap) break;
        at += k;
    }
    return at;
}
