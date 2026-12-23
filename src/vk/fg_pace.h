// [UIT 0574] When the game's own picture goes out after a generated one: half a game frame later. The method is
// totk-pc-recomp's present_pair (MIT), from Savage Wind's present_wait_turn (MIT). Pure arithmetic: tools/tests/test_fg_pace.c.
// [UIT 0575] The game frame's length is taken over the frames the game drew, not over the ones shown: one frame that came too
// late to be shown counted as a frame of double length, the next wait was twice as long, and that made the next one late too
// (first run in the game: 55.7 of 60 frames a second shown).
#pragma once
#include <stdint.h>
typedef struct { uint64_t last_gen, last_n; double interval; } fg_pace;   // interval: ns a game frame, smoothed (0: not known)
// The generated picture before the game's frame number n went out at now. Returns when frame n is due (now itself: at once).
static inline uint64_t fg_pace_gen(fg_pace *p, uint64_t now, uint64_t n) {
    uint64_t frames = n > p->last_n ? n - p->last_n : 1;
    double dt = p->last_gen && now > p->last_gen ? (double)(now - p->last_gen) / (double)frames : 0;
    int gap = p->last_gen && now > p->last_gen && now - p->last_gen >= 100000000ull;
    p->last_gen = now; p->last_n = n;
    if (dt <= 0) return now;
    if (gap) { p->interval = 0; return now; }                     // loading, a menu: start again
    // a clearly different speed counts at once, small changes slowly
    p->interval = p->interval > 0 && dt < p->interval * 1.5 && dt > p->interval / 1.5 ? p->interval + (dt - p->interval) * 0.1 : dt;
    return now + (uint64_t)(p->interval / 2);
}
