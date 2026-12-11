// [UIT 0525] Uniform buffers in a set of their own (TOTK_VK_UBO_SET): the pure parts, without Vulkan state, so that
// tools/tests/test_uboset.c can check them on their own.
//
// Before: one descriptor set per draw holds every binding of the vertex and fragment shader (vkb_shader.c
// make_layouts: support buffer, c0..c16, storage buffers, textures, images per stage). The game's uniform buffers
// (c3..c16), the driver banks (c0, c2) and the shader's own constants (c1) change from draw to draw, so a set with the
// same contents as an earlier one of the submission was rare (uit558: about 13% of draws reused one), and each new set
// copied every descriptor again (vkb_desc.c vkb_db_set) and was hashed whole (vkb_draw.c resolve_set).
// With it on: graphics set 0 keeps the support buffer, storage buffers, textures and images; graphics set 1 only
// c0..c16 of both stages. Binding numbers stay as they were (vertex 0..63, fragment 64..127); only the set of the
// c0..c16 bindings changes (the SPIR-V's DescriptorSet decorations, vkb_uboset_spv). Each set is looked up and made
// on its own, so a draw that changes only uniform buffers makes only the small set 1 and keeps set 0. Compute keeps
// its one set. The binding numbers of a set are those vkb_uboset_in says; check mode (=2) also checks every draw's
// writes against it and the shaders' decorations at creation.
// The idea of not rebuilding what a draw did not change comes from totk-pc-recomp (TOTK_BIND_INC, runtime/vk_exec_draw.c,
// MIT, Copyright (c) 2026 Valiantsin Dzerakh); this splitting of the set is UIT's own, as its descriptor path differs.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define VKB_UBO_FIRST 1u    // VKB_B_CBUF (vkb_shader.h)
#define VKB_UBO_COUNT 17u   // VKB_NCBUF
#define VKB_STAGE_SPAN 64u  // VKB_STAGE_BINDINGS

// Whether graphics binding b belongs to the uniform buffer set (set 1) when split.
static inline int vkb_uboset_is_ubo(uint32_t b) {
    uint32_t r = b % VKB_STAGE_SPAN;
    return b < 2 * VKB_STAGE_SPAN && r >= VKB_UBO_FIRST && r < VKB_UBO_FIRST + VKB_UBO_COUNT;
}
// Whether graphics binding b is in graphics set `set` (0 or 1) when split (in = the bindings make_layouts declares).
static inline int vkb_uboset_in(uint32_t b, int set) { return set ? vkb_uboset_is_ubo(b) : !vkb_uboset_is_ubo(b); }

// The SPIR-V (words, the header's 5 first) after the binding remap: every variable decorated with a uniform buffer
// binding (vkb_uboset_is_ubo) gets DescriptorSet 1, every other keeps its set (0). Returns the number of DescriptorSet
// decorations changed, or -1 when a uniform buffer variable has no DescriptorSet decoration (the shader then stays
// unchanged and must not be used with the split layout) or the words are malformed.
static inline int vkb_uboset_spv(uint32_t *w, size_t n) {
    enum { OP_DECORATE = 71, DEC_BINDING = 33, DEC_SET = 34 };
    if (n < 5) return -1;
    uint32_t bound = w[3];
    if (!bound || bound > (1u << 22)) return -1;
    // ids with a uniform buffer binding: a small open table (shaders have a few dozen bindings)
    enum { TB = 512 };
    uint32_t ids[TB];
    int nids = 0;
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, wc = w[i] >> 16;
        if (!wc || i + wc > n) return -1;
        if (op == OP_DECORATE && wc == 4 && w[i + 2] == DEC_BINDING && vkb_uboset_is_ubo(w[i + 3])) {
            if (nids == TB) return -1;
            ids[nids++] = w[i + 1];
        }
        i += wc;
    }
    if (!nids) return 0;
    int changed = 0, found = 0;
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, wc = w[i] >> 16;
        if (op == OP_DECORATE && wc == 4 && w[i + 2] == DEC_SET) {
            for (int k = 0; k < nids; k++)
                if (ids[k] == w[i + 1]) {
                    found++;
                    if (w[i + 3] != 1) {
                        if (w[i + 3] != 0) return -1;   // only set 0 is expected from the translator
                        changed++;
                    }
                    break;
                }
        }
        i += wc;
    }
    if (found != nids) return -1;
    for (size_t i = 5; i < n;) {   // nothing written until everything checked out
        uint32_t op = w[i] & 0xffff, wc = w[i] >> 16;
        if (op == OP_DECORATE && wc == 4 && w[i + 2] == DEC_SET)
            for (int k = 0; k < nids; k++)
                if (ids[k] == w[i + 1]) { w[i + 3] = 1; break; }
        i += wc;
    }
    return changed;
}
// Check mode: whether every uniform buffer binding of the SPIR-V is in set 1 and every other binding in set 0.
static inline int vkb_uboset_spv_ok(const uint32_t *w, size_t n) {
    enum { OP_DECORATE = 71, DEC_BINDING = 33, DEC_SET = 34 };
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, wc = w[i] >> 16;
        if (!wc || i + wc > n) return 0;
        if (op == OP_DECORATE && wc == 4 && w[i + 2] == DEC_BINDING) {
            uint32_t id = w[i + 1], want = vkb_uboset_is_ubo(w[i + 3]) ? 1u : 0u;
            int seen = 0;
            for (size_t j = 5; j < n;) {
                uint32_t op2 = w[j] & 0xffff, wc2 = w[j] >> 16;
                if (!wc2 || j + wc2 > n) return 0;
                if (op2 == OP_DECORATE && wc2 == 4 && w[j + 2] == DEC_SET && w[j + 1] == id) { if (w[j + 3] != want) return 0; seen = 1; }
                j += wc2;
            }
            if (!seen) return 0;
        }
        i += wc;
    }
    return 1;
}
// Splits a draw's writes (in order) into set 0 and set 1 by binding: indexes into the original array, n0 + n1 = n.
// Returns 0 when a binding is outside both sets' declared range (never with write_stage's bindings).
static inline int vkb_uboset_split(const uint32_t *binding, int n, int *i0, int *n0, int *i1, int *n1) {
    *n0 = *n1 = 0;
    for (int i = 0; i < n; i++) {
        if (binding[i] >= 2 * VKB_STAGE_SPAN) return 0;
        if (vkb_uboset_is_ubo(binding[i])) i1[(*n1)++] = i; else i0[(*n0)++] = i;
    }
    return 1;
}
