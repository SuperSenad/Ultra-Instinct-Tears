// [UIT 0546] The handles a recording thread remembers (src/gfx/vkb_regmemo.h), against a model of the registry with
// versions (UIT 0156): random registrations, submissions and lookups; every remembered answer must be the registry's.
// Broken rules must be caught: ignoring the submission's moment, the submission, or later registrations.
//   cc -O2 -Isrc/gfx tools/tests/test_regmemo.c -o /tmp/regmemo && /tmp/regmemo
#include <stdio.h>
#include <stdlib.h>
#include "vkb_regmemo.h"
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static int fails;
static uint32_t rs = 12345;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
enum { IDS = 6000, HIST = 8 };
typedef struct { uint64_t since[HIST + 1], val[HIST + 1]; int n; } slot;   // oldest first, the last is the current
static slot reg[IDS];
static uint64_t seq = 1, vals = 1;
static void registr(int id) {
    slot *r = &reg[id];
    if (r->n == HIST + 1) { memmove(r->since, r->since + 1, HIST * 8); memmove(r->val, r->val + 1, HIST * 8); r->n--; }
    r->since[r->n] = ++seq; r->val[r->n++] = ++vals;
}
static uint64_t look(int id, uint64_t asof, int *exact) {   // as handle_image_shared: the version of that moment, else the current
    slot *r = &reg[id];
    for (int k = r->n - 1; k >= 0; k--) if (r->since[k] <= asof) { *exact = asof != UINT64_MAX; return r->val[k]; }
    *exact = 0;
    return r->n ? r->val[r->n - 1] : 0;
}
static long run(int breakit, long *hits) {   // returns wrong answers
    static rm_table m; memset(&m, 0, sizeof m); memset(reg, 0, sizeof reg); seq = vals = 1; rs = 777;
    long bad = 0; *hits = 0;
    for (int i = 0; i < IDS; i++) if (rnd() % 4) registr(i);
    uint64_t asof = seq, sub = 1;
    for (long i = 0; i < 3000000; i++) {
        uint32_t a = rnd() % 1000;
        if (a < 4) registr((int)(rnd() % IDS));                                    // the game registers meanwhile
        else if (a == 4) { if (rnd() % 4) sub++;   /* (now and then the moment changes within a submission's number) */ asof = rnd() % 8 ? seq - (rnd() % 3 ? 0 : rnd() % 5) : UINT64_MAX; }   // the next submission
        else {
            int id = (int)(rnd() % (rnd() % 8 ? 300 : IDS)), exact;
            const rm_tex *e = rm_tex_find(&m, (uint32_t)id, breakit == 1 ? (m.t[(uint32_t)id * 0x9E3779B1u >> 21].sub ? m.t[(uint32_t)id * 0x9E3779B1u >> 21].sub : sub) : sub,
                                          breakit == 2 ? m.t[(uint32_t)id * 0x9E3779B1u >> 21].asof : asof,
                                          breakit == 3 ? m.t[(uint32_t)id * 0x9E3779B1u >> 21].seq : seq);
            uint64_t want = look(id, asof, &exact);
            if (e) { ++*hits;
                // a history that overflowed makes the registry fall back to a newer version: the remembered one is the right one
                int over = e->exact && reg[id].n == HIST + 1 && reg[id].since[0] > asof;
                uint64_t got = (uint64_t)(uintptr_t)e->im * 1000 + e->sub % 1000;
                if (!over && got != want * 1000 + sub % 1000) bad++; }
            else if (want) rm_tex_put(&m, (uint32_t)id, sub, asof, seq, exact, (void *)(uintptr_t)want, NULL);
        }
    }
    return bad;
}
int main(void) {
    long hits;
    CHECK(run(0, &hits) == 0);
    CHECK(hits > 1500000);
    printf("remembered answers: %ld of about 2985000, all right\n", hits);
    for (int b = 1; b <= 3; b++) { long h; CHECK(run(b, &h) > 0); }
    static rm_table m;
    uint8_t view[RM_VIEW] = {1, 2, 3};
    rm_tex_put(&m, 5, 1, 9, 9, 1, &m, view);
    const rm_tex *e = rm_tex_find(&m, 5, 1, 9, 99);
    CHECK(e && e->has_view && !memcmp(e->view, view, RM_VIEW));
    rm_tex_put(&m, 5, 1, 9, 9, 0, &m, NULL);
    CHECK(!rm_tex_find(&m, 5, 1, 9, 99) && rm_tex_find(&m, 5, 1, 9, 9) && !rm_tex_find(&m, 5, 1, 9, 9)->has_view);
    CHECK(!rm_samp_find(&m, 3, 1)); rm_samp_put(&m, 3, 1, &m);
    CHECK(rm_samp_find(&m, 3, 1) == &m && !rm_samp_find(&m, 3, 2) && !rm_samp_find(&m, 3 + RM_SAMP, 1));
    for (uint32_t i = 0; i < 1u << 20; i += 7) if (rm_tex_slot(&m, i) < m.t || rm_tex_slot(&m, i) >= m.t + RM_TEX) { CHECK(!"slot"); break; }
    printf(fails ? "regmemo: %d FAILED\n" : "regmemo: all passed\n", fails);
    return fails != 0;
}
