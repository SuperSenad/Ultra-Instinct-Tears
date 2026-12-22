// [UIT 0559] TOTK_VK_TEX_SKIP (default on; =0 as before; =2 checks): a draw that samples exactly what the draw before it
// sampled keeps that draw's texture set, without looking its textures up again.
//
// Why: two draws of three use the same textures, storage buffers and shaders as the one before (UIT 0557's count), and
// still walked all their textures three times (feedback scan, images that need work, the descriptors), hashed the
// result and only then found the set they already had.
//
// What must be the same (ts_same) for the answer to be certain:
//  - the pass (`pass`, `rec`): targets, image layouts and copies cannot change inside one, they all end it first;
//  - the submission and its descriptor memory (`sub`, `gen`) and the registry's moment (`asof`);
//  - the shaders and the texture handles the game bound (`vs`, `fs`, `ver`: bumped when a handle changes);
//  - nothing registered since (`seq`), unless every texture found was already certain for that moment (`loose` 0,
//    UIT 0546's `exact`); no sampler made or changed (`samp`), no
//    image given sharper levels or made again by an upload (`view`);
//  - the support buffer's range (`hdr`).
// Storage buffers can come from pointers in the game's own memory: they are worked out for every draw and compared
// (ts_sbuf_same). A draw that sampled something missing is never kept (the caller's `ok`), so it is counted each time.
// Pure: tools/tests/test_texskip.c. One per thread.
#pragma once
#include <stdint.h>

enum { TS_SBUF = 32 };
typedef struct { uint64_t rec, pass, sub, gen, asof, seq, samp, view, ver; const void *vs, *fs; int hdr; } ts_key;
typedef struct { uint64_t buf, off, len; uint32_t binding; } ts_sbuf;
typedef struct { ts_key k; int ok, loose, nsb; uint64_t set; ts_sbuf sb[TS_SBUF]; } ts_memo;   // ok 0: empty

static inline int ts_same(const ts_memo *m, const ts_key *k) {
    const ts_key *o = &m->k;
    return m->ok && o->pass == k->pass && o->ver == k->ver && o->vs == k->vs && o->fs == k->fs && o->rec == k->rec && o->sub == k->sub &&
           o->gen == k->gen && o->asof == k->asof && o->samp == k->samp && o->view == k->view && o->hdr == k->hdr && (!m->loose || o->seq == k->seq);
}
static inline int ts_sbuf_same(const ts_memo *m, const ts_sbuf *b, int n) {
    if (n != m->nsb) return 0;
    for (int i = 0; i < n; i++)
        if (b[i].buf != m->sb[i].buf || b[i].off != m->sb[i].off || b[i].len != m->sb[i].len || b[i].binding != m->sb[i].binding) return 0;
    return 1;
}
