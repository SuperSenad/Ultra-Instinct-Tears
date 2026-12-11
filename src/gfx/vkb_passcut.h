// [UIT 0467] TOTK_VK_PASS_PARTS (launcher: Performance > CPU+ > Hand the GPU its work at the game's pass ends; off by
// default): with the stream (TOTK_VK_EARLY_STREAM, vkb_early.h) a submission's chunks are cut where the game ends a
// render pass, small at first, and each finished prefix goes to the GPU as soon as it has a few draws.
// Why: the stream and the ramp (UIT 0236 / 0241) cut the first chunks of a submission at 200 draws inside long passes.
// Each such cut ends the pass and the next chunk begins it again on the same targets (a load and a store of every
// attachment), and the GPU only gets its first part once 200 draws are recorded. Cutting at the game's own pass ends
// costs no pass restart: the pass ends there anyway. So with this on:
//   - at a render target change (the end of a game pass) a chunk is cut once it has VKB_PC_FIRST draws (the first chunk
//     of the submission) or VKB_PC_NEXT (the others), instead of 400;
//   - inside a long pass a chunk is cut as before (the ramp: 200 draws for the first six, then 400) but never later than
//     VKB_PC_MAX draws (instead of 600): a long pass at the start of a frame (shadow cascades, the G-buffer) must not
//     hold the first part back (the box model loses 0.8 ms on such a frame without the ramp inside passes);
//   - the stream sends a part once its finished prefix has VKB_PC_FIRST draws (the first part) or VKB_PC_NEXT (later
//     parts), up to VKB_PC_PARTS parts a submission;
//   - from VKB_PC_FALLBACK chunks on, the old rules apply (the chunk table holds MT_MAXCH).
// The idea of cutting at pass ends with a small first part comes from the Triforce project's notes; this is written
// anew for UIT's chunk walk. Box model: tools/tests/test_pass_cuts.c.
#ifndef VKB_PASSCUT_H
#define VKB_PASSCUT_H
#include <stdint.h>

enum { VKB_PC_FIRST = 32, VKB_PC_NEXT = 120, VKB_PC_MAX = 512, VKB_PC_PARTS = 24, VKB_PC_OLD_RT = 400 };
#define VKB_PC_FALLBACK(maxch) ((maxch) * 3 / 4)

// TOTK_VK_PASS_PARTS: "1" / "on" -> 1; anything else (unset, "0", "off", "-") -> 0
static inline int vkb_pc_parse(const char *e) {
    if (!e || !*e) return 0;
    if (e[0] == '1' && !e[1]) return 1;
    if ((e[0] == 'o' || e[0] == 'O') && (e[1] == 'n' || e[1] == 'N') && !e[2]) return 1;
    return 0;
}
// Whether the walk cuts the open chunk before this command. k: chunks cut so far (the open one's index); maxch: the
// table size; rt: the command changes render targets; draw: it is a draw; d: draws in the open chunk; on: pass parts;
// split: TOTK_VK_CHUNK_SPLIT (0: never inside a pass); lim: the old rule's draw limit inside a pass (vkb_chunk_limit:
// the split, or the ramp's smaller limit for the first chunks).
static inline int vkb_pc_cut(int k, int maxch, int rt, int draw, uint64_t d, int on, int split, uint64_t lim) {
    if (k >= maxch - 1) return 0;
    if (on && k < VKB_PC_FALLBACK(maxch)) {
        if (rt) return d >= (uint64_t)(k == 0 ? VKB_PC_FIRST : VKB_PC_NEXT);
        if (draw && split > 0) return d >= (lim && lim < VKB_PC_MAX ? lim : VKB_PC_MAX);
        return 0;
    }
    return (rt && d >= VKB_PC_OLD_RT) || (split > 0 && draw && d >= lim);
}
// The stream's smallest part: sent parts so far -> draws the finished prefix needs (old: VKB_EARLY_MIN_DRAWS always)
static inline uint64_t vkb_pc_min_draws(int on, int sent, uint64_t old_min) {
    if (!on) return old_min;
    return sent == 0 ? VKB_PC_FIRST : VKB_PC_NEXT;
}
static inline int vkb_pc_parts(int on, int stream, int parts) { return on && stream && parts > 1 ? VKB_PC_PARTS : parts; }
#endif
