// [UIT 0548] The hashes of a draw's descriptors (src/gfx/vkb_dhash.h): sets like the replayer's (pointers, aligned offsets,
// small ranges and layouts) that differ in one field, in two swapped fields or in their order must all differ in both
// halves, over millions of sets; no bucket of the table is crowded. A hash that leaves a field out must be caught.
//   cc -O2 -Isrc/gfx tools/tests/test_dhash.c -o /tmp/dhash && /tmp/dhash
#include <stdio.h>
#include <stdlib.h>
#include "vkb_dhash.h"
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)
static uint64_t rs = 88172645463325252ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
typedef struct { uint64_t a, b, c, d; } desc;
typedef struct { uint64_t h1, h2; } pair;
static int drop;
static pair hash(const desc *s, int n) {
    pair p = {DH_INIT1, DH_INIT2};
    for (int i = 0; i < n; i++) dh_add(&p.h1, &p.h2, s[i].a, s[i].b, drop == 1 ? 0 : s[i].c, s[i].d);
    return p;
}
static int cmp1(const void *a, const void *b) { uint64_t x = ((const pair *)a)->h1, y = ((const pair *)b)->h1; return x < y ? -1 : x > y; }
static int cmp2(const void *a, const void *b) { uint64_t x = ((const pair *)a)->h2, y = ((const pair *)b)->h2; return x < y ? -1 : x > y; }
static long same(pair *p, long n, int (*c)(const void *, const void *)) {
    qsort(p, (size_t)n, sizeof *p, c);
    long s = 0; for (long i = 1; i < n; i++) s += !c(&p[i - 1], &p[i]); return s;
}
static void make(desc *s, int n) {
    for (int i = 0; i < n; i++)
        if (i % 3) s[i] = (desc){(uint64_t)(34 + i) << 32 | 1, 0x1f0000000000ull + (rnd() % 4000) * 16, 0x1f1000000000ull + (rnd() % 60000) * 16, 5};
        else s[i] = (desc){(uint64_t)(1 + i) << 32 | 6, 0x1f2000000000ull + (rnd() % 3000) * 16, (rnd() % 260000) * 256, (rnd() % 256) * 16};
}
int main(void) {
    enum { N = 2000000 };
    pair *p = malloc(sizeof *p * (N + 64));
    for (drop = 0; drop < 2; drop++) {
        desc s[40]; make(s, 40);
        long n = 0;
        p[n++] = hash(s, 40);
        for (; n < N;) {   // sets one small step apart, as consecutive draws are
            int i = (int)(rnd() % 40), k = (int)(rnd() % 3);
            desc was = s[i];
            static uint64_t step = 0; step++;
            if (k == 0) s[i].b += 16 * step; else if (k == 1) s[i].c += 256 * step; else s[i].d += 16 * step;
            p[n++] = hash(s, 40);
            if (rnd() % 4) s[i] = was;
        }
        long c1 = same(p, n, cmp1), c2 = same(p, n, cmp2);
        if (!drop) { CHECK(!c1, "two sets with the same first hash"); CHECK(!c2, "two sets with the same second hash"); }
        else CHECK(c1 > 1000 && c2 > 1000, "a hash without the offsets was not caught");
    }
    drop = 0;
    for (int t = 0; t < 200000; t++) {   // fields swapped, descriptors swapped, one more
        desc s[8], u[8]; make(s, 8); __builtin_memcpy(u, s, sizeof s);
        int i = (int)(rnd() % 8), j = (i + 1 + (int)(rnd() % 7)) % 8;
        if (t % 3 == 0) { u[i].b = s[j].b; u[j].b = s[i].b; } else if (t % 3 == 1) { u[i].c = s[i].d; u[i].d = s[i].c; } else { u[i] = s[j]; u[j] = s[i]; }
        if (!__builtin_memcmp(s, u, sizeof s)) continue;
        pair a = hash(s, 8), b = hash(u, 8), c = hash(s, 7);
        if (a.h1 == b.h1 || a.h2 == b.h2 || a.h1 == c.h1 || a.h2 == c.h2) { CHECK(0, "a changed set with an equal hash"); break; }
    }
    static int bucket[8192]; int worst = 0;
    desc s[40]; make(s, 40);
    for (int t = 0; t < 8192 * 16; t++) { s[t % 40].c += 256; pair a = hash(s, 40); int b = (int)((uint32_t)(a.h1 ^ a.h2 >> 32) & 8191); if (++bucket[b] > worst) worst = bucket[b]; }
    CHECK(worst < 50, "the table's buckets are uneven");
    printf(fails ? "dhash: %d FAILED\n" : "dhash: all passed (fullest bucket %d of 16 on average)\n", fails ? fails : worst);
    return fails != 0;
}
