// [UIT 0546] TOTK_VK_REG_MEMO (default on; =0 as before; =2 checks every answer): each recording thread remembers what
// the texture and sampler handles of a submission name, instead of asking the shared registry again (vkb_draw.c
// handle_image, sampler).
//
// Why: a draw looks every texture it samples up three to four times (feedback scan, images that need work, the
// descriptor) and its sampler once, and each lookup took and released the registry's reader lock. Readers do not
// exclude each other, but every take and release writes the lock's one cache line, so with several threads recording
// that line moved between the cores hundreds of thousands of times a frame. The "lock waits" log line never showed
// it: it counts waits behind a writer only. More recording threads made it worse, not better.
//
// What an entry may answer for (rm_tex_find):
//  - only the submission it was made in (`sub`): the image a texture names is fixed for a thread within a submission
//    (vkb_tex.c t_icache relies on the same), and images given up are kept until the submission is done;
//  - only the same moment of the registry (`asof`, UIT 0156: a submission reads the registry as of its submit call);
//  - and either nothing was registered since (`seq`), or the entry is `exact`: the version found was in place at that
//    moment. What was registered at a past moment does not change any more, so later registrations do not matter.
// Samplers have no versions: an entry holds while no sampler was registered or made since (`gen`).
// Pure (no Vulkan, no locks): tools/tests/test_regmemo.c. The tables belong to one thread each.
#pragma once
#include <stdint.h>
#include <string.h>

enum { RM_TEX = 2048, RM_SAMP = 512, RM_VIEW = 16 };   // RM_VIEW: sizeof(view_t), checked where it is used
typedef struct {
    uint64_t sub, asof, seq;   // sub 0: empty
    void *im;
    uint32_t id;
    uint8_t exact, has_view, view[RM_VIEW];
} rm_tex;
typedef struct { uint64_t gen; void *s; int32_t id; } rm_samp;   // gen 0: empty
typedef struct { rm_tex t[RM_TEX]; rm_samp s[RM_SAMP]; } rm_table;

static inline rm_tex *rm_tex_slot(rm_table *m, uint32_t id) { return &m->t[id * 0x9E3779B1u >> 21]; }   // 2048 = 2^11
static inline const rm_tex *rm_tex_find(rm_table *m, uint32_t id, uint64_t sub, uint64_t asof, uint64_t seq) {
    const rm_tex *e = rm_tex_slot(m, id);
    return e->sub == sub && e->id == id && e->asof == asof && (e->exact || e->seq == seq) ? e : 0;
}
// seq: the registry's number read BEFORE the lookup was made (a registration during it then only costs a new lookup)
static inline void rm_tex_put(rm_table *m, uint32_t id, uint64_t sub, uint64_t asof, uint64_t seq, int exact, void *im, const void *view) {
    rm_tex *e = rm_tex_slot(m, id);
    e->sub = sub; e->asof = asof; e->seq = seq; e->im = im; e->id = id;
    e->exact = exact != 0; e->has_view = view != 0;
    if (view) memcpy(e->view, view, RM_VIEW);
}
static inline void *rm_samp_find(rm_table *m, int32_t id, uint64_t gen) {
    const rm_samp *e = &m->s[(uint32_t)id % RM_SAMP];
    return e->gen == gen && e->id == id ? e->s : 0;
}
static inline void rm_samp_put(rm_table *m, int32_t id, uint64_t gen, void *s) {
    rm_samp *e = &m->s[(uint32_t)id % RM_SAMP];
    e->gen = gen; e->id = id; e->s = s;
}
