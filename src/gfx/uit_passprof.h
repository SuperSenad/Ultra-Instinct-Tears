// [UIT 0497] Pass profile over several frames (TOTK_GPU_PASSPROF=<frame>x<count>): every frame of the run gets its
// render passes timed (backend_vk.c), grouped by what the pass draws into and its first fragment shader, and at the end
// the slowest frame is compared with the median one: which kinds of pass took longer, or ran only in the slow frame.
// That names the work behind a periodic GPU spike (one slow frame in every few). Pure rules here, box test
// tools/tests/test_passprof.c.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PPC_GROUPS = 512, PPC_FRAMES_MAX = 64 };

typedef struct { uint64_t key; double ms; uint32_t passes, draws; char label[96]; } ppc_group;
typedef struct {
    uint64_t frame;
    double span, inpass;   // ms first to last timestamp; ms inside passes
    uint32_t passes, ngroups;
    ppc_group g[PPC_GROUPS];
} ppc_frame;
typedef struct { const ppc_group *slow; double base_ms, delta; uint32_t base_passes; } ppc_delta;

static inline uint64_t ppc_hash(const void *p, size_t n, uint64_t h) {
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h;
}
// the group key of one pass: its target size and formats and its first fragment shader
static inline uint64_t ppc_key(uint32_t w, uint32_t h, uint32_t fmt0, uint32_t depth, uint32_t ncolor, const char *fs) {
    uint32_t v[5] = {w, h, fmt0, depth, ncolor};
    uint64_t k = ppc_hash(v, sizeof v, 0xcbf29ce484222325ull);
    return ppc_hash(fs ? fs : "", fs ? strlen(fs) : 0, k);
}
// adds one pass to the frame's groups; a frame with more kinds than PPC_GROUPS puts the rest in its last group
static inline void ppc_add(ppc_frame *f, uint64_t key, double ms, uint32_t draws, const char *label) {
    f->passes++;
    f->inpass += ms;
    for (uint32_t i = 0; i < f->ngroups; i++)
        if (f->g[i].key == key) { f->g[i].ms += ms; f->g[i].passes++; f->g[i].draws += draws; return; }
    ppc_group *g;
    if (f->ngroups < PPC_GROUPS) {
        g = &f->g[f->ngroups++];
        memset(g, 0, sizeof *g);
        g->key = key;
        snprintf(g->label, sizeof g->label, "%s", label ? label : "-");
    } else {
        g = &f->g[PPC_GROUPS - 1];
        snprintf(g->label, sizeof g->label, "(other kinds)");
    }
    g->ms += ms; g->passes++; g->draws += draws;
}
static inline const ppc_group *ppc_find(const ppc_frame *f, uint64_t key) {
    for (uint32_t i = 0; i < f->ngroups; i++) if (f->g[i].key == key) return &f->g[i];
    return NULL;
}
static int ppc_span_cmp(const void *a, const void *b) {
    double x = (*(const ppc_frame *const *)a)->span, y = (*(const ppc_frame *const *)b)->span;
    return x < y ? -1 : x > y ? 1 : 0;
}
// the slowest frame (by span) and the median one; 0 when fewer than 2 frames
static inline int ppc_pick(const ppc_frame *const *fr, int n, int *slow, int *median) {
    if (n < 2) return 0;
    const ppc_frame **s = (const ppc_frame **)malloc(sizeof *s * (size_t)n);
    if (!s) return 0;
    memcpy(s, fr, sizeof *s * (size_t)n);
    qsort(s, (size_t)n, sizeof *s, ppc_span_cmp);
    const ppc_frame *m = s[(n - 1) / 2], *x = s[n - 1];
    free(s);
    for (int i = 0; i < n; i++) { if (fr[i] == x) *slow = i; if (fr[i] == m) *median = i; }
    return 1;
}
static int ppc_delta_cmp(const void *a, const void *b) {
    double x = ((const ppc_delta *)a)->delta, y = ((const ppc_delta *)b)->delta;
    return x < y ? 1 : x > y ? -1 : 0;
}
// the slow frame's groups by how much longer they took than in the base frame, largest first; returns how many
// (at most max) took longer
static inline int ppc_diff(const ppc_frame *slow, const ppc_frame *base, ppc_delta *out, int max) {
    ppc_delta *all = (ppc_delta *)malloc(sizeof *all * (slow->ngroups ? slow->ngroups : 1));
    if (!all) return 0;
    int n = 0;
    for (uint32_t i = 0; i < slow->ngroups; i++) {
        const ppc_group *b = ppc_find(base, slow->g[i].key);
        double d = slow->g[i].ms - (b ? b->ms : 0);
        if (d <= 0) continue;
        all[n].slow = &slow->g[i]; all[n].base_ms = b ? b->ms : 0; all[n].base_passes = b ? b->passes : 0; all[n].delta = d;
        n++;
    }
    qsort(all, (size_t)n, sizeof *all, ppc_delta_cmp);
    if (n > max) n = max;
    memcpy(out, all, sizeof *out * (size_t)n);
    free(all);
    return n;
}
// TOTK_GPU_PASSPROF: "<frame>" or "<frame>x<count>" (count 1..PPC_FRAMES_MAX); 0 when unset or not a frame
static inline long long ppc_parse(const char *e, int *count) {
    *count = 1;
    if (!e || !*e) return 0;
    char *end = NULL;
    long long f = strtoll(e, &end, 10);
    if (f <= 0) return 0;
    if (end && (*end == 'x' || *end == 'X')) {
        long c = strtol(end + 1, NULL, 10);
        *count = c < 1 ? 1 : c > PPC_FRAMES_MAX ? PPC_FRAMES_MAX : (int)c;
    }
    return f;
}
