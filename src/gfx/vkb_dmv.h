// [UIT 0473] TOTK_DLSS_DRAW_MV: motion vectors of each draw for DLSS - the bookkeeping on the CPU (pure C, no Vulkan;
// tools/tests/test_dmv.c). Written for this port; the idea (store each draw's vertex positions, find the same draw
// in the last frame, draw both again into the motion target) comes from the Triforce project's notes.
//
// Every draw on the G-buffer depth that DLSS jitters gets a slot in a positions buffer of two halves (this frame's and
// the last one's, by the stamp's parity). Its vertex shader (vkb_spv_pos_store) stores the final clip position of each
// vertex and instance there: slot = [header][span * ninst vec4], the header being written by the GPU as (stamp, span,
// ninst, stamp) so that a draw the recording skipped (a shader still compiling) is seen as missing, not as stale data.
//
// The same draw in the last frame: draws are keyed twice, and the n-th draw with a key this frame pairs with the n-th
// draw with that key last frame (the game issues the same scene in the same order):
//   key 1: vertex and fragment shader, index buffer address, vertex buffer 0 address, index / vertex count, index type,
//          base vertex or first vertex, instances;
//   key 2 (when key 1 finds nothing: buffers moved): the same without the two addresses, plus the span.
// A pair also needs the same span and instance count (the stored arrays line up index for index). Grass and other
// instanced draws pair instance i with instance i. A draw with no pair, or over the budget, gets no per-draw motion: the
// camera motion (or the game's motion buffer, UIT 0465) stays there.
//
// The span: the vertex indices a draw can reach, counted from vlo. Non-indexed: its vertices exactly. Indexed: index
// + base vertex reaches at most 2^bits of the index type, and no further than the vertex buffers' vertices.
// [UIT 0576] With the smallest and largest index known (dmv_ixr, read from the index buffer once and kept) it is exactly that
// range. Before, one draw reserved thousands to 65,536 vertices: in Lookout Landing the default budget held 59 of 3,260 draws, all
// of them ground and buildings, and Link never got his own motion.
// [UIT 0576] And only draws that move get a slot: sig is a hash of what places the object (its matrix, a character's bones). While
// it is the same as in the last frame the camera's motion is the right one already. A draw that moved keeps its slot for
// DMV_HOLD frames more, so the frame it stops in still pairs. sig 0: nothing to tell by (ground, grass): never.
#pragma once
#include <stdint.h>
#include <string.h>

enum { DMV_IT_U8 = 0, DMV_IT_U16 = 1, DMV_IT_U32 = 2, DMV_NONINDEXED = 3 };
enum { DMV_TAB = 16384, DMV_MAX_DRAWS = 6144, DMV_SPAN_MAX = 1u << 20, DMV_SIG = 32768, DMV_HOLD = 4, DMV_IXR = 4096, DMV_IXR_AGE = 256 };
#define DMV_NONE 0xffffffffu

typedef struct {
    uint64_t vs, fs;          // shader identities (hashes of their keys)
    uint64_t ibuf, vbuf0;     // guest addresses (0: none)
    uint32_t count;           // indices or vertices
    uint32_t itype;           // DMV_IT_* or DMV_NONINDEXED
    int32_t first;            // base vertex (indexed) or first vertex
    uint32_t base_instance, ninst;
    uint32_t vb_elems;        // vertices in the per-vertex streams the shader reads (0: unknown)
    uint32_t imin, imax, ranged;   // [UIT 0576] ranged: the indices lie in imin..imax
    uint64_t sig;             // [UIT 0576] see above
    uint32_t nth1;            // [UIT 0576] filled by dmv_wants: which of the draws with this key 1 it is
} dmv_in;

typedef struct {
    uint32_t off;             // the slot's first vec4 (the header), counted over the whole buffer; DMV_NONE: no slot
    uint32_t prev;            // the last frame's slot of the same draw; DMV_NONE: no pair
    uint32_t span, vlo, ilo, ninst, stamp;
    int how;                  // 0 none, 1 key 1, 2 key 2
} dmv_out;

typedef struct { uint64_t k; uint32_t v; uint8_t used; } dmv_ent;   // v: a record + 1, or a counter
typedef struct { uint32_t off, span, ninst; uint8_t taken; } dmv_rec;
typedef struct { uint64_t k, sig; uint32_t stamp, hold; } dmv_sig;
typedef struct {
    dmv_ent tab[2][DMV_TAB];  // [stamp & 1]: this frame's and the last frame's draws by (key, n)
    dmv_rec rec[2][DMV_MAX_DRAWS];
    uint32_t cap;             // vec4 per half (the budget)
    uint32_t stamp, used, draws;
    int have_prev;
    // statistics since the caller last cleared them
    uint64_t n_cand, n_slot, n_k1, n_k2, n_none, n_budget, n_span, n_draws_full, verts, n_still;
    dmv_sig sig[DMV_SIG];     // [UIT 0576] by (key 1, n), kept from frame to frame
} dmv_state;

static inline uint64_t dmv_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    h *= 0xff51afd7ed558ccdull;
    return h ^ (h >> 33);
}
static inline uint64_t dmv_hash_str(const char *s, int n) {   // a shader key (hex text), for the identities above
    uint64_t h = 0xcbf29ce484222325ull;
    for (int i = 0; s && i < n && s[i]; i++) h = (h ^ (uint8_t)s[i]) * 0x100000001b3ull;
    return h;
}

// span / vlo / ilo of a draw; 0 when it cannot be bounded
static inline uint32_t dmv_span(const dmv_in *d, uint32_t *vlo, uint32_t *ilo) {
    *ilo = d->base_instance;
    if (d->itype == DMV_NONINDEXED) { *vlo = (uint32_t)d->first; return d->first < 0 ? 0 : d->count; }
    *vlo = (uint32_t)d->first;
    if (d->ranged) {   // [UIT 0576]
        if (d->imax < d->imin || d->imax - d->imin >= DMV_SPAN_MAX) return 0;
        *vlo = (uint32_t)d->first + d->imin;
        return d->imax - d->imin + 1;
    }
    uint64_t span = d->itype == DMV_IT_U8 ? 256u : d->itype == DMV_IT_U16 ? 65536u : 0;
    if (d->vb_elems) {
        int64_t left = (int64_t)d->vb_elems - (int64_t)d->first;
        if (left <= 0) return 0;
        if (!span || (uint64_t)left < span) span = (uint64_t)left;
    }
    return span > DMV_SPAN_MAX ? 0 : (uint32_t)span;
}

static inline void dmv_init(dmv_state *s, uint32_t cap_vec4) { memset(s, 0, sizeof *s); s->cap = cap_vec4; }

// a new frame (the first G-buffer draw): the slots of the frame before last are free again
static inline void dmv_frame_begin(dmv_state *s) {
    s->have_prev = s->stamp != 0 && s->draws > 0;
    s->stamp++;
    s->used = 0; s->draws = 0;
    memset(s->tab[s->stamp & 1], 0, sizeof s->tab[0]);
}
// a frame DLSS did not finish (no upscale, a reset): nothing pairs with it
static inline void dmv_forget(dmv_state *s) { memset(s->tab, 0, sizeof s->tab); s->draws = 0; s->have_prev = 0; }

static inline dmv_ent *dmv_find(dmv_ent *t, uint64_t k, int add) {
    if (!k) k = 1;
    for (uint32_t i = (uint32_t)k & (DMV_TAB - 1), n = 0; n < 64; i = (i + 1) & (DMV_TAB - 1), n++) {
        if (t[i].used && t[i].k == k) return &t[i];
        if (!t[i].used) { if (!add) return NULL; t[i].used = 1; t[i].k = k; return &t[i]; }
    }
    return NULL;
}
static inline uint64_t dmv_key1(const dmv_in *d) {
    uint64_t h = dmv_mix(dmv_mix(dmv_mix(1, d->vs), d->fs), d->ibuf);
    h = dmv_mix(dmv_mix(h, d->vbuf0), (uint64_t)d->count << 8 | d->itype);
    return dmv_mix(dmv_mix(h, (uint32_t)d->first), d->ninst);
}
static inline uint64_t dmv_key2(const dmv_in *d, uint32_t span) {
    uint64_t h = dmv_mix(dmv_mix(dmv_mix(2, d->vs), d->fs), (uint64_t)d->count << 8 | d->itype);
    return dmv_mix(dmv_mix(h, span), d->ninst);
}
// the n-th draw of a key this frame: n is counted in a table entry of its own (key with n = 0xffffffff)
static inline uint32_t dmv_nth(dmv_ent *t, uint64_t k) {
    dmv_ent *c = dmv_find(t, dmv_mix(k, 0xffffffffull), 1);
    if (!c) return DMV_NONE;
    return c->v++;
}

// [UIT 0576] did the draw (key 1, the n-th) move since the last frame, or within the last DMV_HOLD ones?
static inline int dmv_moves(dmv_state *s, uint64_t k, uint64_t sig) {
    if (!sig) return 0;
    if (!k) k = 1;
    dmv_sig *e = NULL;
    for (uint32_t i = (uint32_t)k & (DMV_SIG - 1), n = 0; n < 16; i = (i + 1) & (DMV_SIG - 1), n++) {
        dmv_sig *q = &s->sig[i];
        if (q->k == k) { e = q; break; }
        if (!e && (!q->k || s->stamp - q->stamp > 2)) e = q;   // free, or not drawn lately
    }
    if (!e) return 0;
    if (e->k != k || s->stamp - e->stamp != 1) { *e = (dmv_sig){k, sig, s->stamp, 0}; return 0; }   // new: nothing to compare with
    if (e->sig != sig) { e->sig = sig; e->hold = DMV_HOLD; }
    else if (e->hold) e->hold--;
    e->stamp = s->stamp;
    return e->hold != 0;
}

// [UIT 0576] The smallest and largest index of an index buffer, kept by its address: read again after DMV_IXR_AGE frames, or when
// its first, middle and last bytes changed (the memory was used for something else). A range that is out of date costs the draw some
// of its motion, never a store outside its slot (the shaders check every vertex against the span).
typedef struct { uint64_t ibuf, mark; uint32_t count, itype, restart, stamp, lo, hi; } dmv_ixr;
static inline uint64_t dmv_ix_mark(const uint8_t *p, uint64_t bytes) {
    uint64_t a = 0, b = 0, c = 0;
    uint32_t n = bytes < 8 ? (uint32_t)bytes : 8;
    memcpy(&a, p, n); memcpy(&b, p + (bytes - n) / 2, n); memcpy(&c, p + bytes - n, n);
    return dmv_mix(dmv_mix(a, b), c);
}
static inline int dmv_ix_range(dmv_ixr *tab, const void *ix, uint64_t ibuf, uint32_t count, uint32_t itype, int restart, uint32_t stamp, uint32_t *lo, uint32_t *hi) {
    if (!ix || !count || itype > DMV_IT_U32) return 0;
    uint64_t mark = dmv_ix_mark(ix, (uint64_t)count << itype);
    dmv_ixr *e = &tab[dmv_mix(ibuf, (uint64_t)count << 8 | itype) & (DMV_IXR - 1)];
    if (e->ibuf != ibuf || e->count != count || e->itype != itype || e->restart != (uint32_t)restart || e->mark != mark || stamp - e->stamp > DMV_IXR_AGE) {
        uint32_t l = 0xffffffffu, h = 0;
#define DMV_SCAN(T) do { const T *p = ix; T cut = (T)~(T)0; for (uint32_t i = 0; i < count; i++) { T v = p[i]; if (restart && v == cut) continue; if (v < l) l = v; if (v > h) h = v; } } while (0)
        if (itype == DMV_IT_U8) DMV_SCAN(uint8_t); else if (itype == DMV_IT_U16) DMV_SCAN(uint16_t); else DMV_SCAN(uint32_t);
#undef DMV_SCAN
        *e = (dmv_ixr){ibuf, mark, count, itype, (uint32_t)restart, stamp, l, h};
    }
    *lo = e->lo; *hi = e->hi;
    return e->lo <= e->hi;
}

// [UIT 0576] a candidate draw, in the frame's order (the walk), before the work of finding its index range: 1 when it moves
static inline int dmv_wants(dmv_state *s, dmv_in *d) {
    s->n_cand++;
    uint64_t k1 = dmv_key1(d);
    d->nth1 = dmv_nth(s->tab[s->stamp & 1], k1);
    if (d->nth1 == DMV_NONE) { s->n_budget++; return 0; }
    if (!dmv_moves(s, dmv_mix(k1, d->nth1), d->sig)) { s->n_still++; return 0; }
    return 1;
}
// the slot of a draw dmv_wants said 1 to. Fills *o; returns 1 when the draw got a slot.
static inline int dmv_assign(dmv_state *s, const dmv_in *d, dmv_out *o) {
    memset(o, 0, sizeof *o);
    o->off = o->prev = DMV_NONE;
    o->stamp = s->stamp;
    uint32_t vlo, ilo, span = dmv_span(d, &vlo, &ilo), ninst = d->ninst ? d->ninst : 1;
    if (!span || !d->count) { s->n_span++; return 0; }
    uint64_t need = 1 + (uint64_t)span * ninst;
    if (s->draws >= DMV_MAX_DRAWS) { s->n_draws_full++; return 0; }
    if (need > s->cap || s->used + need > s->cap) { s->n_budget++; return 0; }
    dmv_ent *cur = s->tab[s->stamp & 1], *old = s->tab[(s->stamp & 1) ^ 1];
    uint64_t k1 = dmv_key1(d), k2 = dmv_key2(d, span);
    uint32_t n1 = d->nth1, n2 = dmv_nth(cur, k2);
    if (n1 == DMV_NONE || n2 == DMV_NONE) { s->n_budget++; return 0; }   // (the table is full)
    uint64_t c1 = dmv_mix(k1, n1), c2 = dmv_mix(k2, n2);
    o->off = ((s->stamp - 1) & 1) * s->cap + s->used;   // the first frame (stamp 1) in the first half
    o->span = span; o->vlo = vlo; o->ilo = ilo; o->ninst = ninst;
    s->used += (uint32_t)need;
    s->draws++;
    s->n_slot++;
    s->verts += need - 1;
    dmv_rec *r = &s->rec[s->stamp & 1][s->draws - 1];
    r->off = o->off; r->span = span; r->ninst = ninst; r->taken = 0;
    dmv_ent *e1 = dmv_find(cur, c1, 1), *e2 = dmv_find(cur, c2, 1);
    if (e1) e1->v = s->draws;
    if (e2) e2->v = s->draws;
    if (s->have_prev) {
        dmv_rec *pr = s->rec[(s->stamp & 1) ^ 1];
        for (int how = 1; how <= 2; how++) {
            dmv_ent *p = dmv_find(old, how == 1 ? c1 : c2, 0);
            if (!p || !p->v || p->v > DMV_MAX_DRAWS) continue;
            dmv_rec *q = &pr[p->v - 1];
            if (q->taken || q->span != span || q->ninst != ninst) continue;
            q->taken = 1;   // a slot of the last frame pairs once, whichever key found it
            o->prev = q->off; o->how = how;
            if (how == 1) s->n_k1++; else s->n_k2++;
            return 1;
        }
    }
    s->n_none++;
    return 1;
}
