// [UIT 0518] Box test for the uniform update overlays (src/gfx/vkb_ubov.h, used by src/gfx/backend_vk.c and vkb_draw.c).
//   cc -O2 -Wall -Wextra -Isrc/gfx tools/tests/test_ubov.c -o /tmp/tubov && /tmp/tubov
// Random submissions of uniform updates, uniform bindings, storage and vertex reads, storage stores, buffer copies and
// other pass ends are replayed twice: the old way (every update written into memory in order, as vkCmdUpdateBuffer
// between two full barriers did) and the new way, with the same rules as the backend: the walk (or the one recording
// thread) makes the overlays and notes other GPU writes; each recording thread keeps its pending copies, copies them at
// a pass end, the end of its chunk, or before a draw that reads or writes pending bytes other than through a binding
// served whole; a binding reads the overlay when ubov_find says UBOV_HIT. The GPU then runs the recorded commands in
// chunk order. Every read must see the same bytes both ways, with one thread and with chunks recorded by several
// threads in any order. Also counted: the pass ends caused by updates both ways.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vkb_ubov.h"

enum { BASE = 0x100000, SPAN = 96 << 10, MAXOPS = 12000, SCRATCH = 64 << 20 };
enum { O_UPD, O_BIND, O_SREAD, O_SWRITE, O_COPY, O_PEND };
typedef struct { int op; uint64_t a, n; uint32_t seed; } op_t;
static op_t ops[MAXOPS];
static int nops;

static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static void fill(uint8_t *d, uint64_t n, uint32_t seed) { for (uint64_t i = 0; i < n; i++) d[i] = (uint8_t)(seed * 2654435761u >> (i % 24) ^ (uint32_t)i * 31u); }

static uint8_t mem0[SPAN], pool[SPAN], ref_pool[SPAN];
static uint8_t scratch[SCRATCH];
static uint64_t scratch_at;
static ubov_list L;
// what each read saw (reference and new), as a hash per op
static uint64_t ref_seen[MAXOPS], new_seen[MAXOPS];
static uint64_t fnv(const uint8_t *p, uint64_t n) { uint64_t h = 1469598103934665603ull; for (uint64_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull; return h; }

// GPU commands recorded by the new way, per chunk
enum { G_WRITE, G_COPYOV, G_READ_POOL, G_READ_OV };
typedef struct { int k; uint64_t a, n; uint32_t seed; int ent; int op; } gcmd;
static gcmd *gc[64];
static int ngc[64], capgc[64];
static void gput(int ch, gcmd c) {
    if (ngc[ch] == capgc[ch]) { capgc[ch] = capgc[ch] ? capgc[ch] * 2 : 1024; gc[ch] = realloc(gc[ch], sizeof(gcmd) * (size_t)capgc[ch]); }
    gc[ch][ngc[ch]++] = c;
}
static long upd_pass_ends_new, upd_pass_ends_old, made, served;

static uint64_t rand_aligned(uint64_t max_n, uint64_t *n) {
    // uniform-like blocks: 256-aligned mostly, sizes multiple of 16
    uint64_t sz = 16 * (1 + rnd() % (max_n / 16));
    uint64_t a = BASE + (rnd() % ((SPAN - sz) / 16)) * 16;
    if (rnd() % 3) a = BASE + ((a - BASE) & ~255ull) % (SPAN - sz);
    *n = sz;
    return a;
}
static int heavy;   // most commands updates and bindings: more than one submission's lists hold
static void gen(int n, int dense) {
    nops = n;
    for (int i = 0; i < n; i++) {
        op_t *o = &ops[i];
        uint64_t r = rnd() % 100;
        o->seed = (uint32_t)rnd();
        if (heavy) r = r < 60 ? 0 : r < 95 ? 50 : r;
        if (r < 30) o->op = O_UPD;
        else if (r < 70) o->op = O_BIND;
        else if (r < 78) o->op = O_SREAD;
        else if (r < 84) o->op = O_SWRITE;
        else if (r < 88) o->op = O_COPY;
        else o->op = O_PEND;
        uint64_t sz;
        o->a = rand_aligned(o->op == O_SREAD || o->op == O_SWRITE ? 4096 : 1024, &sz);
        o->n = sz;
        if (o->op == O_BIND && i > 0 && rnd() % 2) {   // often the block an earlier update wrote, or a part of it
            for (int j = i - 1; j >= 0 && j > i - 40; j--) if (ops[j].op == O_UPD) {
                o->a = ops[j].a; o->n = ops[j].n;
                if (rnd() % 4 == 0 && o->n > 32) { o->a += 16; o->n -= 32; }
                if (rnd() % 6 == 0) o->n += 64;   // larger than the update: not served
                break;
            }
        }
        if (dense && (o->op == O_UPD || o->op == O_BIND)) { o->a = BASE + 0x4000 + (rnd() % 32) * 32; o->n = 32; }
        if (o->a + o->n > BASE + SPAN) o->n = BASE + SPAN - o->a;
    }
}
static void ref_run(void) {
    memcpy(ref_pool, mem0, SPAN);
    for (int i = 0; i < nops; i++) {
        op_t *o = &ops[i];
        uint8_t *p = ref_pool + (o->a - BASE);
        if (o->op == O_UPD || o->op == O_SWRITE || o->op == O_COPY) { fill(p, o->n, o->seed); if (o->op == O_UPD) upd_pass_ends_old++; }
        else if (o->op == O_BIND || o->op == O_SREAD) ref_seen[i] = fnv(p, o->n);
    }
}
// the recording thread state
static ubov_pend P;
// [UIT 0520] the copies left out (a later pending update covers them whole), as backend_vk.c ubov_flush; and a wrong
// rule (a later one only overlapping) that the replay must catch
static long covered;
static int broken_cover(const ubov_pend *p, const ubov_list *L, int i) {
    for (int j = i + 1; j < p->n; j++)
        if (ubov_overlaps(L->e[p->ent[j]].lo, L->e[p->ent[j]].hi, L->e[p->ent[i]].lo, L->e[p->ent[i]].hi)) return 1;
    return 0;
}
static int (*cover)(const ubov_pend *, const ubov_list *, int) = ubov_pend_covered;
static void flush(int ch) {
    for (int i = 0; i < P.n; i++) {
        if (cover(&P, &L, i)) { covered++; continue; }
        gput(ch, (gcmd){G_COPYOV, 0, 0, 0, P.ent[i], -1});
    }
    ubov_pend_clear(&P);
}
// writer side (the walk, or the one thread): an update made an overlay?
static int make(int i) {
    op_t *o = &ops[i];
    if (scratch_at + o->n > SCRATCH) return -1;
    fill(scratch + scratch_at, o->n, o->seed);
    int k = ubov_add(&L, o->a, o->n, (uint64_t)i + 1, 0, scratch_at);
    if (k >= 0) scratch_at += o->n;
    return k;
}
static void walk_op(int i) {   // the writer's notes for op i (EX_WALK / the one thread)
    op_t *o = &ops[i];
    if (o->op == O_SWRITE || o->op == O_COPY) ubov_foreign(&L, o->a, o->n, (uint64_t)i + 1);
}
static int mt_made[MAXOPS];
static void record(int i, int ch, int mt) {
    op_t *o = &ops[i];
    uint64_t seq = (uint64_t)i + 1;
    switch (o->op) {
    case O_UPD: {
        int k = mt ? mt_made[i] : make(i);
        if (k >= 0 && ubov_pend_add(&P, &L, k)) { made++; break; }
        if (!mt) ubov_foreign(&L, o->a, o->n, seq);   // the old way, as backend_vk.c update_buffer
        flush(ch); upd_pass_ends_new++;
        gput(ch, (gcmd){G_WRITE, o->a, o->n, o->seed, -1, i});
        break;
    }
    case O_BIND: {
        if (ubov_pend_overlap(&P, &L, o->a, o->n) && ubov_find(&L, o->a, o->n, seq, NULL) != UBOV_HIT) { flush(ch); upd_pass_ends_new++; }
        int k;
        if (ubov_find(&L, o->a, o->n, seq, &k) == UBOV_HIT) { served++; gput(ch, (gcmd){G_READ_OV, o->a, o->n, 0, k, i}); }
        else gput(ch, (gcmd){G_READ_POOL, o->a, o->n, 0, -1, i});
        break;
    }
    case O_SREAD:
        if (ubov_pend_overlap(&P, &L, o->a, o->n)) { flush(ch); upd_pass_ends_new++; }
        gput(ch, (gcmd){G_READ_POOL, o->a, o->n, 0, -1, i});
        break;
    case O_SWRITE:
        if (!mt) ubov_foreign(&L, o->a, o->n, seq);
        if (ubov_pend_overlap(&P, &L, o->a, o->n)) { flush(ch); upd_pass_ends_new++; }
        gput(ch, (gcmd){G_WRITE, o->a, o->n, o->seed, -1, i});
        break;
    case O_COPY:   // outside a pass: the pass end copies first
        if (!mt) ubov_foreign(&L, o->a, o->n, seq);
        flush(ch);
        gput(ch, (gcmd){G_WRITE, o->a, o->n, o->seed, -1, i});
        break;
    case O_PEND: flush(ch); break;
    }
}
static void gpu_run(int nch) {
    memcpy(pool, mem0, SPAN);
    for (int ch = 0; ch < nch; ch++)
        for (int j = 0; j < ngc[ch]; j++) {
            gcmd *c = &gc[ch][j];
            const ubov_ent *e = c->ent >= 0 ? &L.e[c->ent] : NULL;
            if (c->k == G_WRITE) fill(pool + (c->a - BASE), c->n, c->seed);
            else if (c->k == G_COPYOV) memcpy(pool + (e->lo - BASE), scratch + e->off, e->hi - e->lo);
            else if (c->k == G_READ_POOL) new_seen[c->op] = fnv(pool + (c->a - BASE), c->n);
            else new_seen[c->op] = fnv(scratch + e->off + (c->a - e->lo), c->n);
        }
}
static int run(int n, int mt, int dense, const char *what) {
    gen(n, dense);
    for (int i = 0; i < SPAN; i++) mem0[i] = (uint8_t)rnd();
    ref_run();
    ubov_reset(&L); ubov_pend_clear(&P); scratch_at = 0;
    for (int c = 0; c < 64; c++) ngc[c] = 0;
    int nch = 1;
    if (!mt) {
        for (int i = 0; i < nops; i++) record(i, 0, 0);
        flush(0);
    } else {
        // the walk first (as far as the chunks need it), in order
        for (int i = 0; i < nops; i++) {
            mt_made[i] = ops[i].op == O_UPD ? make(i) : -1;
            if (ops[i].op == O_UPD && mt_made[i] < 0) ubov_foreign(&L, ops[i].a, ops[i].n, (uint64_t)i + 1);   // walk_command: vkb_ucap_drop
            walk_op(i);
        }
        // chunks: random cuts; recorded in a random order by threads of their own (each its own pending list)
        int cut[65]; nch = 2 + (int)(rnd() % 30); cut[0] = 0; cut[nch] = nops;
        for (int c = 1; c < nch; c++) cut[c] = (int)(rnd() % (uint64_t)nops);
        for (int a = 1; a < nch; a++) for (int b = a + 1; b < nch; b++) if (cut[b] < cut[a]) { int t = cut[a]; cut[a] = cut[b]; cut[b] = t; }
        int order[64];
        for (int c = 0; c < nch; c++) order[c] = c;
        for (int c = nch - 1; c > 0; c--) { int j = (int)(rnd() % (uint64_t)(c + 1)); int t = order[c]; order[c] = order[j]; order[j] = t; }
        for (int q = 0; q < nch; q++) {
            int ch = order[q];
            ubov_pend_clear(&P);
            for (int i = cut[ch]; i < cut[ch + 1]; i++) record(i, ch, 1);
            flush(ch);   // the end of the chunk (pass_end_why(PE_SUBMIT) in mt_record)
        }
    }
    gpu_run(nch);
    int bad = 0;
    if (memcmp(pool, ref_pool, SPAN)) {   // [UIT 0520] and memory after the submission
        if (bad++ < 5) fprintf(stderr, "%s: memory after the submission differs\n", what);
    }
    for (int i = 0; i < nops; i++)
        if ((ops[i].op == O_BIND || ops[i].op == O_SREAD) && ref_seen[i] != new_seen[i]) {
            if (bad++ < 5) fprintf(stderr, "%s: op %d (%s %#llx+%llu) differs\n", what, i, ops[i].op == O_BIND ? "bind" : "sread",
                                   (unsigned long long)ops[i].a, (unsigned long long)ops[i].n);
        }
    return bad;
}

int main(void) {
    int fails = 0, runs = 0;
    // unit checks of the lookups
    {
        ubov_reset(&L);
        int a = ubov_add(&L, 0x1000, 256, 10, 0, 0), b = ubov_add(&L, 0x1080, 64, 20, 0, 256);
        int k = -1;
        if (a != 0 || b != 1) { fprintf(stderr, "add\n"); fails++; }
        if (ubov_find(&L, 0x1000, 256, 5, NULL) != UBOV_NONE) { fprintf(stderr, "before it: none\n"); fails++; }
        if (ubov_find(&L, 0x1000, 256, 15, &k) != UBOV_HIT || k != 0) { fprintf(stderr, "whole: hit\n"); fails++; }
        if (ubov_find(&L, 0x1000, 256, 25, NULL) != UBOV_MISS) { fprintf(stderr, "newer part inside: miss\n"); fails++; }
        if (ubov_find(&L, 0x1080, 64, 25, &k) != UBOV_HIT || k != 1) { fprintf(stderr, "newer whole: hit\n"); fails++; }
        if (ubov_find(&L, 0x1000, 512, 15, NULL) != UBOV_MISS) { fprintf(stderr, "larger: miss\n"); fails++; }
        if (ubov_find(&L, 0x2000, 256, 25, NULL) != UBOV_NONE) { fprintf(stderr, "elsewhere: none\n"); fails++; }
        ubov_foreign(&L, 0x1000, 16, 30);
        if (ubov_find(&L, 0x1000, 64, 35, NULL) != UBOV_MISS) { fprintf(stderr, "after another write: miss\n"); fails++; }
        if (ubov_find(&L, 0x1000, 64, 15, NULL) != UBOV_HIT) { fprintf(stderr, "before another write: hit\n"); fails++; }
        if (ubov_at(&L, 20, 0x1080, 64) != 1 || ubov_at(&L, 21, 0x1080, 64) != -1) { fprintf(stderr, "by position\n"); fails++; }
        ubov_foreign(&L, 0x9000, 16, 40);
        if (atomic_load(&L.nf) != 1) { fprintf(stderr, "a write over no overlay is not kept\n"); fails++; }
        if (ubov_add(&L, 0x3000, 65540, 50, 0, 0) != -1 || ubov_add(&L, 0x3000, 64, 5, 0, 0) != -1) { fprintf(stderr, "refusals\n"); fails++; }
    }
    for (int r = 0; r < 300; r++) {
        char what[64];
        int n = 200 + (int)(rnd() % 8000);
        snprintf(what, sizeof what, "run %d one thread", r);
        fails += run(n, 0, r % 10 == 9, what) != 0; runs++;
        snprintf(what, sizeof what, "run %d chunks", r);
        fails += run(n, 1, r % 10 == 9, what) != 0; runs++;
    }
    // more updates than one submission holds: the rest the old way, still the same bytes
    heavy = 1;
    for (int r = 0; r < 6; r++) {
        uint32_t before = 0;
        fails += run(MAXOPS, r & 1, 0, r & 1 ? "full lists, chunks" : "full lists, one thread") != 0; runs++;
        before = atomic_load(&L.n);
        if (before != UBOV_MAX) { fprintf(stderr, "full lists: %u overlays, not %d\n", before, UBOV_MAX); fails++; }
    }
    heavy = 0;
    // [UIT 0520] the wrong cover rule must be caught (reads or memory differ) in some runs
    {
        long keep = covered;
        int caught = 0;
        cover = broken_cover;
        for (int r = 0; r < 40; r++) caught += run(200 + (int)(rnd() % 4000), r & 1, r % 4 == 3, "broken cover rule (expected to differ)") != 0;
        cover = ubov_pend_covered;
        covered = keep;
        if (!caught) { fprintf(stderr, "a cover rule that only needs an overlap was not caught\n"); fails++; }
        printf("test_ubov: broken cover rule caught in %d of 40 runs (expected: some)\n", caught);
    }
    {   // unit: covered only by a later one that holds it whole
        ubov_reset(&L); ubov_pend_clear(&P);
        int a = ubov_add(&L, 0x1000, 256, 1, 0, 0), b = ubov_add(&L, 0x1040, 64, 2, 0, 0), c = ubov_add(&L, 0x1000, 512, 3, 0, 0);
        int d = ubov_add(&L, 0x2000, 64, 4, 0, 0), e = ubov_add(&L, 0x2020, 64, 5, 0, 0);
        ubov_pend_add(&P, &L, a); ubov_pend_add(&P, &L, b); ubov_pend_add(&P, &L, c); ubov_pend_add(&P, &L, d); ubov_pend_add(&P, &L, e);
        if (!ubov_pend_covered(&P, &L, 0) || !ubov_pend_covered(&P, &L, 1) || ubov_pend_covered(&P, &L, 2) || ubov_pend_covered(&P, &L, 3)
            || ubov_pend_covered(&P, &L, 4)) { fprintf(stderr, "cover rule\n"); fails++; }
        ubov_pend_clear(&P);
    }
    printf("test_ubov: %d runs; updates that ended a pass: old way %ld, overlays %ld (%ld updates kept the pass, %ld bindings "
           "served from overlays, %ld copies left out as covered); %s\n", runs, upd_pass_ends_old, upd_pass_ends_new, made, served, covered,
           fails ? "FAILED" : "all ok");
    return fails != 0;
}
