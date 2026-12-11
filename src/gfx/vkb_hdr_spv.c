// [UIT 0492] See vkb_hdr_spv.h. Adapted from totk-pc-recomp (runtime/vk_hdr.c, MIT; Copyright (c) 2026 Valiantsin
// Dzerakh): the same recognition (constants and resource names, not a hash, so a retranslated shader is still found)
// and the same rewrite; here on our loader's words before its binding renumbering (vkb_shader.c load).
#include "vkb_hdr_spv.h"

#include <stdlib.h>
#include <string.h>

enum { OP_NAME = 5, OP_EXT_INST_IMPORT = 11, OP_EXT_INST = 12, OP_TYPE_FLOAT = 22, OP_CONSTANT = 43, OP_VARIABLE = 59,
       OP_STORE = 62, OP_ACCESS_CHAIN = 65, OP_DECORATE = 71, DEC_BINDING = 33, DEC_SET = 34, SC_OUTPUT = 3,
       GLSL_FMAX = 40, GLSL_FCLAMP = 43 };

static int name_is(const uint32_t *a, uint32_t len, const char *s) {   // OpName's string after the id
    size_t n = strlen(s);
    return (size_t)(len - 2) * 4 >= n + 1 && !memcmp(a + 1, s, n + 1);
}

int vkb_hdr_fsr_unclamp(uint32_t *w, size_t *words) {
    size_t n = *words;
    if (n < 5) return 0;
    uint32_t bound = w[3], glsl = 0, float_type = 0, zero = 0, one = 0;
    int magic = 0, tex = 0;
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return 0;
        const uint32_t *a = w + i + 1;
        if (op == OP_EXT_INST_IMPORT && len >= 3 && name_is(a, len, "GLSL.std.450")) glsl = a[0];
        else if (op == OP_TYPE_FLOAT && len == 3 && a[1] == 32) float_type = a[0];
        else if (op == OP_CONSTANT && len == 4) {
            magic |= (a[2] == 0x7ef07ebbu) | (a[2] == 0x7ef19fffu) << 1;
            if (a[0] == float_type && float_type && a[2] == 0) zero = a[1];
            if (a[0] == float_type && float_type && a[2] == 0x3f800000u) one = a[1];
        } else if (op == OP_NAME && len >= 3 && name_is(a, len, "fp_t_tcb_8")) tex = 1;
        i += len;
    }
    if (magic != 3 || !tex) return 0;
    if (!glsl || !zero || !one || !bound) return -1;
    uint8_t *out = calloc(bound, 1);   // id -> 1: a pointer into an Output variable, 2: a value stored through one
    if (!out) return 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (op == OP_VARIABLE && len >= 4 && a[2] == SC_OUTPUT && a[1] < bound) out[a[1]] = 1;
        else if (op == OP_ACCESS_CHAIN && len >= 4 && a[2] < bound && out[a[2]] == 1 && a[1] < bound) out[a[1]] = 1;
        else if (op == OP_STORE && len >= 3 && a[0] < bound && out[a[0]] == 1 && a[1] < bound) out[a[1]] = 2;
    }
    int changed = 0;
    size_t k = 5;   // the write position: never past the read position, as instructions only shrink
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;   // result type, result, set, instruction, x, min, max
        if (op == OP_EXT_INST && len == 8 && a[2] == glsl && a[3] == GLSL_FCLAMP && a[1] < bound && out[a[1]] == 2 &&
            a[5] == zero && a[6] == one) {
            uint32_t ins[7] = {7u << 16 | OP_EXT_INST, a[0], a[1], a[2], GLSL_FMAX, a[4], zero};
            memmove(w + k, ins, sizeof ins);
            k += 7, changed++;
        } else {
            memmove(w + k, w + i, len * sizeof *w);
            k += len;
        }
        i += len;
    }
    free(out);
    *words = k;
    return changed ? changed : -1;
}

static const char *const tm_names[5] = {"support_buffer", "fp_t_tcb_8", "fp_t_tcb_A", "fp_c1", "fp_c3"};

int vkb_hdr_tonemap_swap(uint32_t **spirv, size_t *words, const uint32_t *repl, size_t m) {
    const uint32_t *w = *spirv;
    size_t n = *words;
    if (!w || n < 5 || !repl || m < 5) return 0;
    // the game's constants: the BT.601 red weight, -1/ln 2 (e^-x as exp2), 2/3 (the grade's red weight), the bloom clamp
    static const float want[4] = {0.298900008f, -1.44269502f, 0.666666687f, 10000.0f};
    uint32_t float_type = 0, found = 0, ids[5] = {0}, bind[5] = {0}, set[5] = {0};
    int has[5] = {0};
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return 0;
        const uint32_t *a = w + i + 1;
        if (op == OP_TYPE_FLOAT && len == 3 && a[1] == 32) float_type = a[0];
        else if (op == OP_CONSTANT && len == 4 && a[0] == float_type && float_type)
            for (int k = 0; k < 4; k++) {
                float f;
                memcpy(&f, &a[2], 4);
                if (f == want[k]) found |= 1u << k;
            }
        else if (op == OP_NAME && len >= 3)
            for (int k = 0; k < 5; k++)
                if (name_is(a, len, tm_names[k])) ids[k] = a[0];
        i += len;
    }
    if (found != 15) return 0;
    for (int k = 0; k < 5; k++) if (!ids[k]) return 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) {   // those variables' bindings and sets
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (op == OP_DECORATE && len == 4)
            for (int k = 0; k < 5; k++)
                if (a[0] == ids[k]) {
                    if (a[1] == DEC_BINDING) bind[k] = a[2], has[k] |= 1;
                    else if (a[1] == DEC_SET) set[k] = a[2], has[k] |= 2;
                }
    }
    for (int k = 0; k < 5; k++) if (!(has[k] & 1)) return 0;   // a set may be left implicit (0)
    uint32_t *out = malloc(m * sizeof *out);
    if (!out) return 0;
    memcpy(out, repl, m * sizeof *out);
    uint32_t bound = out[3], *ours = calloc(bound ? bound : 1, sizeof *ours);   // id -> our binding + 1
    if (!ours) { free(out); return 0; }
    for (size_t i = 5; i < m; i += out[i] >> 16) {
        uint32_t op = out[i] & 0xffff, len = out[i] >> 16, *a = out + i + 1;
        if (!len) break;
        if (op == OP_DECORATE && len == 4 && a[1] == DEC_BINDING && a[2] < 5) {
            if (a[0] < bound) ours[a[0]] = a[2] + 1;
            a[2] = bind[a[2]];
        }
    }
    for (size_t i = 5; i < m; i += out[i] >> 16) {
        uint32_t op = out[i] & 0xffff, len = out[i] >> 16, *a = out + i + 1;
        if (!len) break;
        if (op == OP_DECORATE && len == 4 && a[1] == DEC_SET && a[0] < bound && ours[a[0]]) a[2] = set[ours[a[0]] - 1];
    }
    free(ours);
    free(*spirv);
    *spirv = out;
    *words = m;
    return 1;
}
