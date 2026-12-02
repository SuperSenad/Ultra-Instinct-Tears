// [UIT 0477] Frame ahead (TOTK_FRAME_AHEAD, on by default since test build 8, =0 off): the game's one wait a frame for the frame it
// presented last (the nvnSyncWait whose return address is the frame wait site) waits for the frame before it instead,
// so the game builds the next frame while the GPU still runs this one. The idea is totk-pc-recomp's sync_ahead; this
// is UIT's own code over UIT's back end. Pure rules here (box test tools/tests/test_ahead.c); hle_nvn.c applies them.
//
// Safety: the early return only happens when every submission between the older frame and the asked one is known
// (a record in the back end's ring) and none of them has the GPU read game memory itself while it runs (FW_GM: an
// in-place pool bind, a pool copy taken from game memory, a mirror's source). Pool copies are taken on the CPU when
// the mode is on, so most submissions have no such read. Whatever cannot be told is the full wait, as before.
#pragma once
#include <stdint.h>

enum { UA_SCAN = 64 };   // at most this many submissions between the two frames are checked; more: the full wait
// why a wait was not made a frame late (the log line's counts)
enum { UA_LATE, UA_DONE, UA_NOT_LAST, UA_NO_FRAMES, UA_GAME_MEMORY, UA_UNKNOWN, UA_TOO_MANY, UA_N };

typedef struct { uint64_t p0, p1; } ua_frames;   // the newest fence (or token) at the last two presents
static inline void ua_present(ua_frames *s, uint64_t newest) { s->p1 = s->p0; s->p0 = newest; }

// clean(ctx, f): 1 when submission f is known and its GPU work reads no game memory, 0 when it does, -1 unknown.
// want: the fence asked for; done: the newest fence complete now; p0/p1 in the same (GPU fence) space.
// Returns the fence to wait for and, in *why, the reason.
static inline uint64_t ua_target(uint64_t p0, uint64_t p1, uint64_t want, uint64_t done, int (*clean)(void *, uint64_t),
                                 void *ctx, int *why) {
    if (done >= want) { *why = UA_DONE; return want; }
    if (!p1 || p1 >= p0) { *why = UA_NO_FRAMES; return want; }
    if (want > p0 || want <= p1) { *why = UA_NOT_LAST; return want; }
    if (want - p1 > UA_SCAN) { *why = UA_TOO_MANY; return want; }
    for (uint64_t f = p1 + 1; f <= want; f++) {
        int c = clean(ctx, f);
        if (c < 0) { *why = UA_UNKNOWN; return want; }
        if (!c) { *why = UA_GAME_MEMORY; return want; }
    }
    *why = UA_LATE;
    return p1 > done ? p1 : done;
}
static const char *const ua_why_name[UA_N] = {"a frame late", "GPU already done", "not the last frame's fence",
                                              "no two frames yet", "GPU reads game memory", "no record", "too many submissions"};
