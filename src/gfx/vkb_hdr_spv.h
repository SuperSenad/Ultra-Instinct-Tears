// [UIT 0492] HDR output's two SPIR-V rewrites of the game's translated fragment shaders (vkb_hdr_spv.c), adapted from
// totk-pc-recomp (runtime/vk_hdr.c vk_hdr_shader_swap / fsr_unclamp, MIT; Copyright (c) 2026 Valiantsin Dzerakh).
// Pure (no Vulkan), tested by tools/tests/test_hdr_spv.c with shaders shaped like the game's.
#pragma once
#include <stddef.h>
#include <stdint.h>

// The game's FSR 1 pass (its own upscale after the tonemap, when DLSS / FSR 3.1 do not replace it) ends with
// clamp(colour, 0, 1), which would cut HDR highlights to the HUD's white: those clamps of a value stored to the
// shader's output become max(x, 0). Recognised by FSR's two reciprocal constants and its one texture fp_t_tcb_8.
// Returns the clamps changed (> 0; *words shrinks by one per clamp), -1: that shader but no output clamp found, 0: any
// other shader (unchanged).
int vkb_hdr_fsr_unclamp(uint32_t *w, size_t *words);
// The game's tonemap (its constants 0.2989 / -1/ln 2 / 2/3 / 10000 and its resources support_buffer, fp_t_tcb_8,
// fp_t_tcb_A, fp_c1, fp_c3) becomes repl (shaders/hdr_tonemap.frag), each of repl's bindings 0..4 given the game's
// binding and set of the same resource. 1: *spirv is a new malloc'd module (the old one freed), 0: not that shader.
int vkb_hdr_tonemap_swap(uint32_t **spirv, size_t *words, const uint32_t *repl, size_t repl_words);
