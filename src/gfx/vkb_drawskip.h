// [UIT 0549] TOTK_VK_DRAW_SKIP (default on; =0 as before; =2 checks): the fixed-function state and the vertex layout of
// a draw are worked out again only when something they come from changed since this thread's last draw.
//
// Before, every draw built all ~40 dynamic states and the whole vertex input description from the game's state and
// compared each with what the command buffer already had (vkb_draw.c dyn): the driver was spared, the work was not.
// Now the game's state has a version, bumped when a command changes it (a command that sets what is set already does
// not), and a draw whose version and other inputs equal the last draw's in the same command buffer has nothing to do.
// Check mode works everything out and counts a draw that would have been left out wrongly (a state did change).
// Pure: tools/tests/test_drawskip.c.
#pragma once
#include <stdint.h>
#include <string.h>

// Sets dst to src; bumps the version when that changes it or it was not set before (*has, NULL: always counts as set).
static inline void dsk_put(uint64_t *ver, void *dst, const void *src, size_t n, int *has) {
    if ((!has || *has) && !memcmp(dst, src, n)) return;
    memcpy(dst, src, n);
    if (has) *has = 1;
    ++*ver;
}
typedef struct {   // everything the dynamic state depends on besides the versioned state
    uint64_t rec, ver;               // the command buffer (0: empty); the state's version
    uint32_t ncolor, w, h, topo, jit;
    float jx, jy;
} dsk_dyn;
typedef struct { uint64_t rec, ver; const void *vs; uint32_t ints; } dsk_vin;   // the same for the vertex layout
static inline int dsk_dyn_same(const dsk_dyn *a, const dsk_dyn *b) {
    return a->rec == b->rec && a->ver == b->ver && a->ncolor == b->ncolor && a->w == b->w && a->h == b->h && a->topo == b->topo &&
           a->jit == b->jit && (!a->jit || (a->jx == b->jx && a->jy == b->jy));
}
static inline int dsk_vin_same(const dsk_vin *a, const dsk_vin *b) { return a->rec == b->rec && a->ver == b->ver && a->vs == b->vs && a->ints == b->ints; }
