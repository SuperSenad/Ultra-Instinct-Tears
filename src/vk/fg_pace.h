// [UIT 0574] When the game's own picture goes out after a generated one: half a game frame later. The method is
// totk-pc-recomp's present_pair (MIT), from Savage Wind's present_wait_turn (MIT). Pure arithmetic: tools/tests/test_fg_pace.c.
// [UIT 0575] The game frame's length is taken over the frames the game drew, not over the ones shown: one frame that came too
// late to be shown counted as a frame of double length, the next wait was twice as long, and that made the next one late too
// (first run in the game: 55.7 of 60 frames a second shown).
#pragma once
#include <stdint.h>
typedef struct { uint64_t last_gen, last_n; double interval; } fg_pace;   // interval: ns a game frame, smoothed (0: not known)
// The generated picture before the game's frame number n went out at now. Returns when frame n is due (now itself: at once).
// [UIT 0579] waiting: the frame after it is ready already, so this one goes out after a quarter of a game frame, to catch up.
static inline uint64_t fg_pace_gen(fg_pace *p, uint64_t now, uint64_t n, int waiting) {
    uint64_t frames = n > p->last_n ? n - p->last_n : 1;
    double dt = p->last_gen && now > p->last_gen ? (double)(now - p->last_gen) / (double)frames : 0;
    int gap = p->last_gen && now > p->last_gen && now - p->last_gen >= 100000000ull;
    p->last_gen = now; p->last_n = n;
    if (dt <= 0) return now;
    if (gap) { p->interval = 0; return now; }                     // loading, a menu: start again
    // a clearly different speed counts at once, small changes slowly
    p->interval = p->interval > 0 && dt < p->interval * 1.5 && dt > p->interval / 1.5 ? p->interval + (dt - p->interval) * 0.1 : dt;
    return now + (uint64_t)(p->interval / (waiting ? 4 : 2));
}
// [UIT 0580] The game's period with frame generation: two pictures a frame that fill the screen exactly (60 FPS on a 120 Hz screen)
// leave no room to catch up: after any hitch the pictures stay a little late, and the clocks' small difference loses one now and
// then (measured on a 120 Hz screen: 59.6 of 60 frames a second had their pair, and 59.1 of 59.1 with this). 1.5 % slower (59.1 FPS)
// it catches up; NVIDIA's frame generation holds the game below the screen's rate for the same reason. (The driver still takes the
// generated picture only a refresh after the last one, 7.6 ms in the log's "handing over". That is harmless: a simulation of it
// has the game's picture out 11 ms after it is finished at 60 and 7 to 8 at 59.1, and timing the half step from before that wait
// instead of after it, which gets rid of the wait, makes it 9 to 10.) Only when the target is about half the screen's rate:
// with a much higher one the player has not set it for frame generation, and holding it down to half would cost real frames.
static inline uint64_t fg_period(uint64_t period, double screen_hz) {
    if (!period || screen_hz < 50) return period;
    double shown = 2e9 / (double)period, most = screen_hz * 0.985;
    return shown > most && shown < screen_hz * 1.1 ? (uint64_t)(2e9 / most) : period;
}
// [UIT 0579] The finished frames that wait to be shown. Without frame generation only the newest counts, so nothing is shown later
// than it could be. With it a frame that came while the pair before it was on its way out is kept, and shown next: at 60 FPS the
// pair takes 8 of the 16.7 ms, so two frames finished close together happen several times a second, and the older one was lost
// (seen in the game: 57 of 60 frames a second got their generated picture).
typedef struct { int pending, gen; uint64_t seq; } fg_out;
static inline int fg_next(const fg_out *o, int n) {   // which goes out next (-1: none): the oldest
    int k = -1;
    for (int i = 0; i < n; i++) if (o[i].pending && (k < 0 || o[i].seq < o[k].seq)) k = i;
    return k;
}
static inline int fg_drop(const fg_out *o, int n) {   // which is given up now that another came (-1: none; ask again until none)
    int c = 0, newest = -1, oldest = fg_next(o, n);
    for (int i = 0; i < n; i++) if (o[i].pending) { c++; if (newest < 0 || o[i].seq > o[newest].seq) newest = i; }
    return c > (newest >= 0 && o[newest].gen ? 2 : 1) ? oldest : -1;
}
