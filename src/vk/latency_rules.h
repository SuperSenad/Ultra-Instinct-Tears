// [UIT 0545] The rules of the low-latency code (latency.c) that need no driver. Pure, for tools/tests/test_latency.c.
//
// 1. Which frame a present shows. Reflex matches a frame's markers with its present by an id. A picture goes from the
//    game's present through the translation, submit and present threads, so the one being shown is usually older than
//    the newest frame the game has finished. Before, the present carried that newest frame's id: ids of frames shown
//    were skipped or given to another frame, depending on how the threads happened to line up.
// 2. How long the game waits for the driver's "start the next frame". A real wait is shorter than a frame (it is what is
//    left of the frame after the game's own work), so more than about one usual frame means the signal is late. Before,
//    the wait was up to 50 ms: with late signals the game stood still for up to five frames, several times a second
//    (2026-12-21, RTX 3080 Ti at ~95 FPS: 5-16 hitches in 300 frames, none with Reflex off).
// 3. When to stop: signals that keep coming late (more than about one in 100 frames for a while) turn the waiting off for
//    the session. A few late ones, as after loading, do not.
// 4. [UIT 0547] Which queue submits belong to which frame, and when the "render submission" markers of a frame are set.
//    A frame's GPU work goes to the queue from the submit thread, mostly after the game has already presented the frame
//    and slept for the next one. Before, both markers were set at the game's present, around nothing, and no submit said
//    which frame it was for: the driver had to guess from the order things happened to arrive in, with two or three
//    frames under way at once, and its pacing went wrong when the threads' timing shifted a little.
#pragma once
#include <stdint.h>

// The id for a present of frame `shown` (0: not known, or no game frame). ended: the newest frame whose markers are all
// set; last: the id of the last present that had one. 0: present without an id (a repaint, or a frame not ended yet).
static inline uint64_t lat_present_id(uint64_t shown, uint64_t ended, uint64_t last) {
    return shown && shown <= ended && shown > last ? shown : 0;
}

// [UIT 0547] The frame whose submits are under way (one thread at a time, in queue order; frames only go up).
typedef struct { uint64_t open, done; } lat_submits;   // open: started and not ended (0: none); done: the newest ended
enum { LAT_TAG = 1, LAT_START = 2, LAT_END_BEFORE = 4 };
// Before a submit for `frame` (0: not a game frame's). LAT_TAG: the submit carries the frame's id; LAT_START: set the
// frame's start markers first; LAT_END_BEFORE: end the frame *prev first (it was never shown: the window was behind).
static inline int lat_submit(lat_submits *s, uint64_t frame, uint64_t *prev) {
    if (!frame || frame <= s->done || (s->open && frame < s->open)) return 0;   // late work of a frame already ended: no id
    int r = LAT_TAG;
    if (frame != s->open) {
        if (s->open) { *prev = s->open; s->done = s->open; r |= LAT_END_BEFORE; }
        s->open = frame;
        r |= LAT_START;
    }
    return r;
}
// After the frame's last submit (its picture goes to the window next). 1: set its end marker now.
static inline int lat_submit_last(lat_submits *s, uint64_t frame) {
    if (!frame || s->open != frame) return 0;
    s->open = 0; s->done = frame;
    return 1;
}

enum { LAT_LATE_STOP = 12, LAT_LATE_FORGET = 100 };   // stop at 12 late signals, one forgotten every 100 frames
#define LAT_WAIT_MIN_MS 4.0
#define LAT_WAIT_MAX_MS 50.0
typedef struct { double mean_ms; uint64_t last_ns; int late, frames; } lat_guard;   // {0} at the start

// After a frame's wait, at now_ns: the usual time between frames (one long frame counts at most twice the usual).
static inline void lat_guard_frame(lat_guard *g, uint64_t now_ns) {
    if (g->last_ns && now_ns > g->last_ns) {
        double ms = (double)(now_ns - g->last_ns) / 1e6;
        if (!(g->mean_ms > 0)) g->mean_ms = ms < LAT_WAIT_MAX_MS ? ms : LAT_WAIT_MAX_MS;
        else g->mean_ms += ((ms < 2 * g->mean_ms ? ms : 2 * g->mean_ms) - g->mean_ms) / 16;
    }
    g->last_ns = now_ns;
    if (++g->frames >= LAT_LATE_FORGET) { g->frames = 0; if (g->late) g->late--; }
}
// How long to wait at most, in ns: one usual frame, within 4..50 ms (50 until one is known).
static inline uint64_t lat_guard_limit(const lat_guard *g) {
    double ms = g->mean_ms > 0 ? g->mean_ms : LAT_WAIT_MAX_MS;
    return (uint64_t)((ms < LAT_WAIT_MIN_MS ? LAT_WAIT_MIN_MS : ms > LAT_WAIT_MAX_MS ? LAT_WAIT_MAX_MS : ms) * 1e6);
}
// A wait ended without its signal. 1: too many, stop waiting for the session.
static inline int lat_guard_late(lat_guard *g) { return ++g->late >= LAT_LATE_STOP; }
