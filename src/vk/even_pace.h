// [UIT 0591] Even frame timing (TOTK_EVEN_FRAMES): when a finished frame goes to the screen. The game's extra lighting work,
// 30 times a second, makes about one frame in ten 13 ms long instead of 9 in Lookout Landing at 4K (RTX 3080 Ti): 110 frames a
// second that look like far fewer. Every frame is kept for a moment, about as long as the frames have lately been late, and they
// go out at the average pace; a long one is ready before its turn. The rate stays the same; the picture is some 4 ms older there
// and 2 ms at an even 60. With the frame times of that place's benchmarks: 11 % of the frames uneven before, 0.4 % with it. Pure arithmetic: tools/tests/test_even_pace.c.
#pragma once
#include <stdint.h>
#define EVEN_MIN_NS 3e5          // the least it aims to keep a frame
#define EVEN_MAX_NS 45e5         // the most (also at most 0.45 of a frame)
typedef struct {
    uint64_t ready, due, seq;    // the last frame: finished, sent, its number
    double period, keep;         // ns: a frame, smoothed; how long one is kept
    double step, skip;           // ns between two frames that get here, smoothed; how many are left out before one, smoothed
    // for the log
    double sum_keep; uint64_t n, late;
} even_pace;
// Frame seq was finished at now. Returns when it is due (now: at once).
static inline uint64_t even_pace_due(even_pace *p, uint64_t now, uint64_t seq) {
    double dt = p->ready && now > p->ready ? (double)(now - p->ready) : 0;
    uint64_t frames = seq > p->seq ? seq - p->seq : 1;
    int start = !p->ready || dt <= 0 || dt > 1e8 || p->period <= 0 || dt / (double)frames > p->period * 2.5 || dt / (double)frames < p->period * 0.4;
    p->ready = now; p->seq = seq;
    if (start) {   // the first one, after loading or a menu, or at a clearly different rate: from here
        p->period = dt > 0 && dt <= 1e8 ? dt / (double)frames : 0;
        p->step = p->period * (double)frames; p->skip = 0;
        if (p->keep < EVEN_MIN_NS) p->keep = EVEN_MIN_NS;
        return p->due = now;
    }
    p->period += (dt / (double)frames - p->period) * 0.04;
    p->step += (dt - p->step) * 0.04;
    p->skip += ((double)(frames > 4 ? 4 : frames) - 1 - p->skip) * 0.04;
    // One frame left out now and then: its time stays free. The game faster than the screen (165 FPS at 120 Hz) leaves one out all
    // the time: then every frame that gets here takes an equal turn, instead of 6 ms, 12 ms, 6 ms.
    double turn = p->skip > 0.08 ? p->step : p->period * (double)frames;
    double due = (double)p->due + turn, early = due - (double)now, most = p->period * 0.45;
    if (most > EVEN_MAX_NS) most = EVEN_MAX_NS;
    // late: keep the next ones longer, at once; otherwise a little less every frame (half in about 6 seconds)
    if (early < 0) p->keep += -early * 0.5; else p->keep *= 0.999;
    p->keep = p->keep < EVEN_MIN_NS ? EVEN_MIN_NS : p->keep > most ? most : p->keep;
    due += (p->keep - early) * 0.04;                                    // the pace leans towards that, too little to see
    if (due > (double)now + p->period * 0.9) due = (double)now + p->period * 0.9;   // never into the next frame's turn
    p->n++;
    if (due <= (double)now) { p->late++; return p->due = now; }
    p->sum_keep += due - (double)now;
    return p->due = (uint64_t)due;
}
