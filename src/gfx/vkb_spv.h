// SPIR-V rewrites of translated shaders for the bind state (vkb_spv.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

// Vertex inputs at the locations in locmask (vec4 float in the translation) become uvec4, or ivec4 where signedmask
// has the bit; loads from them are bitcast back to float. *out: a new module (malloc) of *outw words. Returns the
// number of inputs changed (0: nothing to do or a shape not handled - the caller keeps the original).
int vkb_spv_int_inputs(const uint32_t *in, size_t nwords, uint32_t locmask, uint32_t signedmask, uint32_t **out, size_t *outw);
// Locations of the module's Input variables (bit per location).
uint32_t vkb_spv_input_mask(const uint32_t *in, size_t nwords);
// Locations of the module's Output variables (bit per location).
uint32_t vkb_spv_sbuf_reads(const uint32_t *in, size_t nw, uint32_t first, int n);   // storage buffers read (bit per index)
uint32_t vkb_spv_output_mask(const uint32_t *in, size_t nwords);
// [UIT 0341] Locations of the module's Input variables that are vec4 of 32-bit float.
uint32_t vkb_spv_input_f4_mask(const uint32_t *in, size_t nwords);
// [UIT 0341] A vertex module with vec4 float Outputs added at the locations in locmask (none of them declared already),
// stored (0, 0, 0, 1) at the start of the entry point: the console's value for a varying never written. *out: a new
// module (malloc) of *outw words. Returns the number of outputs added (0: a shape not handled - keep the original).
int vkb_spv_default_outputs(const uint32_t *in, size_t nwords, uint32_t locmask, uint32_t **out, size_t *outw);
// [UIT 0351] Every depth compare (OpImageSampleDref{Implicit,Explicit}Lod, OpImageDrefGather and their sparse forms)
// takes FClamp(Dref, 0, 1): the console clamps the reference for the 16-bit depth the game asks for, Vulkan does not
// for the 32-bit float depth it is stored as. Adds the GLSL.std.450 import and the two constants. *out: a new module
// (malloc) of *outw words. Returns the number of compares changed (0: none - the caller keeps the original).
int vkb_spv_dref_clamp(const uint32_t *in, size_t nwords, uint32_t **out, size_t *outw);
// [UIT 0391] The compute module's thread-group size: OpExecutionMode LocalSize set to sz (x, y, z), in place.
// Returns 1 when changed, 0 when it already was sz, -1 when the module has no LocalSize literal (none, or only
// LocalSizeId) and -2 when a WorkgroupSize built-in overrides it (both left as they are).
int vkb_spv_set_local_size(uint32_t *w, size_t nwords, const uint32_t sz[3]);
// [UIT 0473] TOTK_DLSS_DRAW_MV: a vertex module that also stores its final gl_Position, per vertex and instance, at an
// address given in a 32-byte vertex push constant (layout and rules in vkb_spv.c). *out: a new module (malloc) of
// *outw words. Returns the number of returns given the store (0: a shape not handled - keep the original).
int vkb_spv_pos_store(const uint32_t *in, size_t nwords, uint32_t **out, size_t *outw);
