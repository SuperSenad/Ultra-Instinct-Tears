// [UIT 0574] When the game's own picture goes out after a generated one: half the usual time between generated pictures later.
// The method is totk-pc-recomp's present_pair (MIT), from Savage Wind's present_wait_turn (MIT). Pure arithmetic:
// tools/tests/test_fg_pace.c.
#pragma once
#include <stdint.h>
typedef struct { uint64_t last_gen; double interval; } fg_pace;   // interval: ns between generated pictures, smoothed (0: not known)
// A generated picture went out at now. Returns when the game's picture is due (now itself: at once).
static inline uint64_t fg_pace_gen(fg_pace *p, uint64_t now) {
    double dt = p->last_gen && now > p->last_gen ? (double)(now - p->last_gen) : 0;
    p->last_gen = now;
    if (dt <= 0) return now;
    if (dt >= 1e8) { p->interval = 0; return now; }               // a gap (loading, a menu): start again
    // a clearly different speed counts at once, small changes slowly
    p->interval = p->interval > 0 && dt < p->interval * 1.5 && dt > p->interval / 1.5 ? p->interval + (dt - p->interval) * 0.1 : dt;
    return now + (uint64_t)(p->interval / 2);
}
