/* [UIT 0480] A made-up BYML v7 HeapDef with any heaps, {Heaps: {<name>: {Size: v}, ...}} (no game data), for
   tools/tests/test_heap_tex.c and test_fs_romfix.c. */
#ifndef UIT_HEAPDEF_FIXTURE_H
#define UIT_HEAPDEF_FIXTURE_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint8_t *d; size_t n; } HdBuf;
__attribute__((unused)) static void hd_grow(HdBuf *b, size_t k) { b->d = realloc(b->d, b->n + k); memset(b->d + b->n, 0, k); b->n += k; }
__attribute__((unused)) static void hd_w16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
__attribute__((unused)) static void hd_w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
__attribute__((unused)) static uint32_t hd_r32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
__attribute__((unused)) static int hd_cmp(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

/* a BYML v7 HeapDef: {Heaps: {<name>: {Size: v}, ...}} with these heaps */
__attribute__((unused)) static HdBuf heapdef_n(int nh, const char *const *names, const int32_t *sizes) {
    const char *keys[16];
    int nk = 0;
    keys[nk++] = "Heaps", keys[nk++] = "Size";
    for (int i = 0; i < nh; i++) keys[nk++] = names[i];
    qsort(keys, (size_t)nk, sizeof *keys, hd_cmp);
#define KEY(s) ({ int _k = 0; while (strcmp(keys[_k], (s))) _k++; _k; })
    HdBuf b = {0};
    hd_grow(&b, 16);
    memcpy(b.d, "YB", 2), hd_w16(b.d + 2, 7);
    size_t kt = b.n;
    hd_grow(&b, 4 + 4 * (size_t)(nk + 1));
    b.d[kt] = 0xc2, hd_w32(b.d + kt, 0xc2u | (uint32_t)nk << 8);
    for (int i = 0; i < nk; i++) {
        hd_w32(b.d + kt + 4 + 4 * i, (uint32_t)(b.n - kt));
        size_t l = strlen(keys[i]) + 1, at = b.n;
        hd_grow(&b, l), memcpy(b.d + at, keys[i], l);
    }
    hd_w32(b.d + kt + 4 + 4 * nk, (uint32_t)(b.n - kt));
    hd_grow(&b, (4 - b.n % 4) % 4);
    hd_w32(b.d + 4, (uint32_t)kt);
    size_t h[8];
    for (int i = 0; i < nh; i++) {
        h[i] = b.n;
        hd_grow(&b, 4 + 8);
        hd_w32(b.d + h[i], 0xc1u | 1u << 8);
        uint8_t *e = b.d + h[i] + 4;
        hd_w32(e, (uint32_t)KEY("Size") | 0xd1u << 24), hd_w32(e + 4, (uint32_t)sizes[i]);
    }
    size_t heaps = b.n;
    hd_grow(&b, 4 + 8 * (size_t)nh);
    hd_w32(b.d + heaps, 0xc1u | (uint32_t)nh << 8);
    for (int i = 0; i < nh; i++) {
        uint8_t *e = b.d + heaps + 4 + 8 * i;
        hd_w32(e, (uint32_t)KEY(names[i]) | 0xc1u << 24), hd_w32(e + 4, (uint32_t)h[i]);
    }
    size_t root = b.n;
    hd_grow(&b, 12);
    hd_w32(b.d + root, 0xc1u | 1u << 8);
    hd_w32(b.d + root + 4, (uint32_t)KEY("Heaps") | 0xc1u << 24), hd_w32(b.d + root + 8, (uint32_t)heaps);
    hd_w32(b.d + 12, (uint32_t)root);
    return b;
}
__attribute__((unused)) static int32_t heapdef_n_size(const HdBuf *b, int i) {   /* the i-th heap as built */
    size_t root = hd_r32(b->d + 12), heaps = hd_r32(b->d + root + 8), h = hd_r32(b->d + heaps + 4 + 8 * i + 4);
    return (int32_t)hd_r32(b->d + h + 8);
}
#endif
