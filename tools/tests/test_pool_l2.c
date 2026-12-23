// [UIT 0557] Test of src/gfx/vkb_pool_l2.h against a model of the pool table: pools are added, deleted and given up (each
// changes the generation), submissions pass, and every answer the table gives must be what the pool table says now.
// cc -O2 -Wall -Werror -Isrc/gfx tools/tests/test_pool_l2.c -o /tmp/pl2 && /tmp/pl2
#include "vkb_pool_l2.h"
#include <stdio.h>
#include <stdlib.h>
typedef struct { uint64_t lo, hi, id; int ns, on; } pool;
static pool P[80]; static uint64_t gen = 1, sub = 1, ids = 1, s = 88172645463325252ull;
static uint64_t rnd(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
static const pool *find(uint64_t a, uint64_t n) { for (int i = 0; i < 80; i++) if (P[i].on && a >= P[i].lo && a + n <= P[i].hi) return &P[i]; return 0; }
static uint64_t end_of(uint64_t a) { uint64_t b = 0; for (int i = 0; i < 80; i++) if (P[i].on && a >= P[i].lo && a < P[i].hi && P[i].hi - a > b) b = P[i].hi - a; return b; }
int main(void) {
    pl2_t *t = calloc(1, sizeof *t);
    uint64_t hit = 0, miss = 0, eh = 0, em = 0, bad = 0;
    for (int i = 0; i < 80; i++) { uint64_t lo = (uint64_t)(i + 1) << 24; P[i] = (pool){lo, lo + (1u << (16 + i % 8)), ids++, i % 9 == 0, 1}; }
    for (long k = 0; k < 20000000; k++) {
        uint64_t r = rnd();
        if (r % 200000 == 0) { int i = (int)((r >> 32) % 80); P[i].on ^= 1; P[i].id = ids++; gen++; }
        if (r % 300000 == 1) { int i = (int)((r >> 32) % 80); P[i].ns = 1; P[i].id = ids++; gen++; }
        if (r % 50000 == 2) sub++;
        int i = (int)(rnd() % 80); uint64_t sz = P[i].hi - P[i].lo, a = P[i].lo + (rnd() % 64) * (sz / 64), n = rnd() % 5000;
        const ptc_read *e = pl2_find(t, a, n, sub, gen); const pool *p = find(a, n);
        if (e) { hit++; if (!p || (uint64_t)(uintptr_t)e->sbuf != p->id || e->ns != p->ns) bad++; }
        else { miss++; if (p) { ptc_read x = {p->lo, p->hi, sub, gen, p->lo, 0, (void *)(uintptr_t)p->id, !p->ns, p->ns}; pl2_put(t, a, &x); } }
        uint64_t b;
        if (pl2_end(t, a, gen, &b)) { eh++; if (b != end_of(a)) bad++; } else { em++; pl2_end_put(t, a, gen, end_of(a)); }
    }
    pl2_t *z = calloc(1, sizeof *z); uint64_t b;
    if (pl2_find(z, 0, 0, 0, 0) || pl2_end(z, 0, 0, &b)) bad++;   // an empty table answers nothing
    if (pl2_find(t, ~0ull - 10, 100, sub, gen)) bad++;            // a range past the end of memory
    printf("pools: %llu hits, %llu misses; ends: %llu, %llu; wrong %llu\n", (unsigned long long)hit, (unsigned long long)miss, (unsigned long long)eh, (unsigned long long)em, (unsigned long long)bad);
    free(t); free(z); bad += hit < 1000000 || eh < 100000;   // (addresses are spread far wider than a game does)
    printf(bad ? "FAILED\n" : "all ok\n"); return bad != 0;
}
