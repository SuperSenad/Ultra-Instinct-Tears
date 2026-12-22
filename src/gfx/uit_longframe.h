// [UIT 0543] Which frames get a "[long frame]" line (hle_nvn.c, 8 presents after the frame, once its GPU time is known).
// A frame is long when it took over 20 ms, or its GPU work over 16.7 ms, and that is clearly more than the frames just
// before it (their sliding means), so a game that runs steadily at 30 FPS does not fill the log.
// Frames shown while the window is in the background are left out, and so is the first one after it: the background
// cap ([UIT 0303], 30 FPS unless changed) makes them 33 ms long on purpose, and the graphics card lowers its clocks
// meanwhile. Before, one switch to another window was logged as dozens of long frames (2026-12-10 18:08: 80 of 127
// lines), with nothing in the log to tell them from real stutter. They do not move the means either, so the first
// real long frame after coming back is still seen.
// Pure, for tools/tests/test_longframe.c.
#pragma once

typedef struct { double fr, gpu; } uit_lf_means;
#define UIT_LF_MEANS_INIT {16.7, 8}

// fr: the frame time (ms); gpu: its GPU time (ms, < 0: not measured); away: this frame or the one before it was shown
// under the background cap; whole: the frame's record is complete (else only the GPU time counts, for nothing here).
// Returns 1 when the frame is to be logged.
static inline int uit_lf_long(uit_lf_means *m, double fr, double gpu, int away, int whole) {
    if (away || !whole) return 0;
    int lf = fr > 20.0 && fr > 1.4 * m->fr, lg = gpu > 16.7 && gpu > 1.3 * m->gpu;
    m->fr += ((fr < 3 * m->fr ? fr : 3 * m->fr) - m->fr) / 16;
    m->gpu += ((gpu < 3 * m->gpu ? gpu : 3 * m->gpu) - m->gpu) / 16;
    return lf || lg;
}
