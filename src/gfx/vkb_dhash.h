// [UIT 0548] The two 64-bit hashes of a draw's descriptor writes (vkb_draw.c resolve_set), one descriptor at a time.
//
// Before, each of a descriptor's four words went through both hashes one after the other: a chain of eight dependent
// multiplications a descriptor, ~40 descriptors a draw, thousands of draws a frame. Here a descriptor takes three
// 64x64 -> 128 bit multiplications that run side by side, and only their results are chained. Every word reaches two of
// the three, so two sets that differ anywhere have to collide in both hashes to be taken for each other, as before;
// TOTK_VK_UBO_SET=2 (check) still compares a third, independent hash of the same fields (chk_hash).
// Pure: tools/tests/test_dhash.c.
#pragma once
#include <stdint.h>

static inline uint64_t dh_mum(uint64_t a, uint64_t b) { unsigned __int128 r = (unsigned __int128)a * b; return (uint64_t)r ^ (uint64_t)(r >> 64); }
static inline uint64_t dh_rot(uint64_t v, int k) { return v << k | v >> (64 - k); }
#define DH_INIT1 0xcbf29ce484222325ull
#define DH_INIT2 0x84222325cbf29ce4ull
// a: the binding and the descriptor's type; b, c, d: buffer, offset, range or sampler, view, layout
static inline void dh_add(uint64_t *h1, uint64_t *h2, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    uint64_t x = dh_mum(a ^ *h1 ^ 0xa0761d6478bd642full, b ^ 0xe7037ed1a0b428dbull);
    uint64_t y = dh_mum(c ^ *h2 ^ 0x8ebc6af09c88c6e3ull, d ^ 0x589965cc75374cc3ull);
    uint64_t z = dh_mum(b ^ dh_rot(d, 32) ^ 0x1d8e4e27c47d124full, dh_rot(a, 17) ^ c ^ *h1 ^ 0xeb44accab455d165ull);
    *h1 = x ^ dh_rot(z, 23);
    *h2 = y + z;
}
