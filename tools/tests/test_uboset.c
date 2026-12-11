// [UIT 0525] Uniform buffers in a set of their own (src/gfx/vkb_uboset.h): which bindings go to set 1, the SPIR-V
// DescriptorSet rewrite (only uniform buffer variables move, nothing changes when one has no DescriptorSet), the check
// of a rewritten module, and the split of a draw's writes (nothing lost, nothing in the wrong set).
// Broken variants must fail: a rewrite that moves every variable, a membership test one binding off, a split that
// drops the last write.
//   cc -O2 -Isrc/gfx tools/tests/test_uboset.c -o /tmp/uboset && /tmp/uboset
#include <stdio.h>
#include <string.h>
#include "vkb_uboset.h"

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)

// a module: header, then OpDecorate %id DescriptorSet 0 / Binding b for each (id, binding), and an unrelated decoration
static size_t module(uint32_t *w, const uint32_t (*vars)[2], int n, int skip_set_of) {
    size_t k = 0;
    w[k++] = 0x07230203; w[k++] = 0x00010300; w[k++] = 0; w[k++] = 100; w[k++] = 0;
    for (int i = 0; i < n; i++) {
        if ((int)vars[i][0] != skip_set_of) { w[k++] = 4u << 16 | 71; w[k++] = vars[i][0]; w[k++] = 34; w[k++] = 0; }
        w[k++] = 4u << 16 | 71; w[k++] = vars[i][0]; w[k++] = 33; w[k++] = vars[i][1];
    }
    w[k++] = 3u << 16 | 71; w[k++] = 90; w[k++] = 2;   // OpDecorate %90 Block
    return k;
}
static uint32_t set_of(const uint32_t *w, size_t n, uint32_t id) {
    for (size_t i = 5; i < n; i += w[i] >> 16)
        if ((w[i] & 0xffff) == 71 && (w[i] >> 16) == 4 && w[i + 1] == id && w[i + 2] == 34) return w[i + 3];
    return 99;
}
static int is_ubo_off_by_one(uint32_t b) { uint32_t r = b % 64; return b < 128 && r >= 1 && r <= 1 + 17; }

int main(void) {
    // membership: support buffer (0, 64) in set 0; c0..c16 (1..17, 65..81) in set 1; storage 18, textures 34, images 58
    CHECK(!vkb_uboset_is_ubo(0) && !vkb_uboset_is_ubo(64), "support buffers stay in set 0");
    CHECK(vkb_uboset_is_ubo(1) && vkb_uboset_is_ubo(17) && vkb_uboset_is_ubo(65) && vkb_uboset_is_ubo(81), "c0..c16 of both stages in set 1");
    CHECK(!vkb_uboset_is_ubo(18) && !vkb_uboset_is_ubo(82) && !vkb_uboset_is_ubo(34) && !vkb_uboset_is_ubo(58 + 64), "storage, textures, images in set 0");
    CHECK(!vkb_uboset_is_ubo(129) && !vkb_uboset_is_ubo(200), "nothing past the fragment stage");
    int mism = 0;
    for (uint32_t b = 0; b < 128; b++) mism += vkb_uboset_in(b, 0) == vkb_uboset_in(b, 1);
    CHECK(mism == 0, "every binding in exactly one set");
    int caught = 0;
    for (uint32_t b = 0; b < 128; b++) caught += is_ubo_off_by_one(b) != vkb_uboset_is_ubo(b);
    CHECK(caught > 0, "the off-by-one variant was not caught");

    // rewrite
    const uint32_t vars[][2] = {{10, 0}, {11, 1}, {12, 4}, {13, 18}, {14, 34}, {15, 64}, {16, 66}, {17, 81}, {18, 98}, {19, 122}};
    uint32_t w[256], o[256];
    size_t n = module(w, vars, 10, -1);
    memcpy(o, w, sizeof w);
    CHECK(vkb_uboset_spv(w, n) == 4, "four uniform buffers moved");
    for (int i = 0; i < 10; i++) {
        uint32_t want = vkb_uboset_is_ubo(vars[i][1]) ? 1 : 0;
        CHECK(set_of(w, n, vars[i][0]) == want, "each variable in its set");
    }
    CHECK(vkb_uboset_spv_ok(w, n), "the rewritten module passes the check");
    CHECK(!vkb_uboset_spv_ok(o, n), "the original module fails the check (its uniform buffers in set 0)");
    CHECK(vkb_uboset_spv(w, n) == 0 && vkb_uboset_spv_ok(w, n), "a second rewrite changes nothing");
    // broken variant: every DescriptorSet to 1
    uint32_t bad[256];
    memcpy(bad, o, sizeof o);
    for (size_t i = 5; i < n; i += bad[i] >> 16) if ((bad[i] & 0xffff) == 71 && (bad[i] >> 16) == 4 && bad[i + 2] == 34) bad[i + 3] = 1;
    CHECK(!vkb_uboset_spv_ok(bad, n), "the move-everything variant was not caught");
    // a uniform buffer without DescriptorSet: refused, nothing written
    uint32_t m2[256], m2o[256];
    size_t n2 = module(m2, vars, 10, 16);
    memcpy(m2o, m2, sizeof m2);
    CHECK(vkb_uboset_spv(m2, n2) == -1 && !memcmp(m2, m2o, n2 * 4), "a binding without its set: refused, unchanged");
    // a uniform buffer in another set than 0: refused
    memcpy(m2, o, sizeof o);
    for (size_t i = 5; i < n; i += m2[i] >> 16) if ((m2[i] & 0xffff) == 71 && (m2[i] >> 16) == 4 && m2[i + 2] == 34 && m2[i + 1] == 11) m2[i + 3] = 3;
    CHECK(vkb_uboset_spv(m2, n) == -1, "a uniform buffer in set 3: refused");
    // malformed: a word count running past the end
    memcpy(m2, o, sizeof o);
    m2[5] = 200u << 16 | 71;
    CHECK(vkb_uboset_spv(m2, n) == -1 && !vkb_uboset_spv_ok(m2, n), "malformed words refused");

    // the split of a draw's writes
    uint32_t bind[] = {0, 1, 3, 18, 34, 35, 64, 65, 70, 98, 99};
    int i0[16], i1[16], n0, n1, nb = (int)(sizeof bind / sizeof *bind);
    CHECK(vkb_uboset_split(bind, nb, i0, &n0, i1, &n1), "split");
    CHECK(n0 + n1 == nb && n1 == 4, "nothing lost, four uniform buffers");
    int seen[16] = {0};
    for (int i = 0; i < n0; i++) { seen[i0[i]]++; CHECK(vkb_uboset_in(bind[i0[i]], 0), "set 0 member"); }
    for (int i = 0; i < n1; i++) { seen[i1[i]]++; CHECK(vkb_uboset_in(bind[i1[i]], 1), "set 1 member"); }
    for (int i = 0; i < nb; i++) CHECK(seen[i] == 1, "each write once");
    for (int i = 1; i < n0; i++) CHECK(i0[i] > i0[i - 1], "order kept");
    uint32_t over[] = {0, 128};
    CHECK(!vkb_uboset_split(over, 2, i0, &n0, i1, &n1), "a binding past 127 refused");
    // broken variant: drop the last write
    CHECK(vkb_uboset_split(bind, nb - 1, i0, &n0, i1, &n1) && n0 + n1 != nb, "the dropped-write variant was not caught");
    puts(fails ? "FAILURES" : "ok");
    return fails != 0;
}
