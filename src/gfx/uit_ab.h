// [UIT 0470] TOTK_AB (launcher: Advanced > Developer tools > Profiling > A/B test inside one run; off by default): one setting
// is switched between its own value (A) and the other one (B) in timed phases inside one run, A, B, A, B, ..., so both
// are measured at the same place, with the same weather and time of day, without a restart. After the last phase the
// setting goes back to A. TOTK_AB_PHASE_S: seconds a phase (default 30, 5..600); TOTK_AB_PHASES: phases (default 8,
// 2..AB_MAXPH, even). The first AB_SETTLE_S seconds of a phase are not counted (the change settling).
// Each phase ends with one "[A/B]" log line (frames, FPS, ms a frame, its spread, GPU ms, the frame thread's blocked
// ms); F7 (a mark) and the last phase add the summary: A and B over their phases, B - A, and the spread between
// phases of the same side, so a difference smaller than that spread reads as none.
// Settings (each flipped where it is read, between submissions or at the next call; never mid-submission):
//   copy        Performance > CPU+ > Faster command list copies (TOTK_CMD_COPY_FAST)
//   passparts   Performance > CPU+ > Hand the GPU its work at the game's pass ends (TOTK_VK_PASS_PARTS; needs the stream)
//   ramp        Performance > CPU+ > Hand the GPU its first pieces of a frame sooner (TOTK_VK_CHUNK_RAMP)
//   fence       the early fence return of Performance > CPU+ > Shorter waits for the GPU (test) on and off (needs that
//               setting on: the recording stays the same in both phases, only the wait changes)
//   fencereset  Performance > CPU+ > Shorter waits: only for results the game cleared (test) (needs the one above)
// The idea of an A/B inside one run comes from the Triforce project's notes; written anew. Logic only (no threads):
// tools/tests/test_ab.c; hle_nvn.c drives it at each present on the frame thread.
#ifndef UIT_AB_H
#define UIT_AB_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { AB_NONE, AB_COPY, AB_PASSPARTS, AB_RAMP, AB_FENCE, AB_FENCERESET, AB_KNOBS };
static const char *const uit_ab_key[AB_KNOBS] = {"", "copy", "passparts", "ramp", "fence", "fencereset"};
static const char *const uit_ab_what[AB_KNOBS] = {"", "Faster command list copies", "Hand the GPU its work at the game's pass ends",
                                                   "Hand the GPU its first pieces of a frame sooner", "Shorter waits for the GPU (the early return)",
                                                   "Shorter waits: only for results the game cleared"};
enum { AB_MAXPH = 64, AB_SETTLE_S = 3, AB_LAG = 16 };
typedef struct { uint64_t frames, gpu_n; double fr, fr2, gpu, blk; } ab_acc;
typedef struct {
    int knob, a_val;           // the setting and its value in A phases (B: !a_val)
    int nph, phase, done;      // phases, the current one, all done
    uint64_t ph_ns, t0;        // phase length; when the current one began
    ab_acc ph[AB_MAXPH];
    uint64_t lag_f[AB_LAG]; signed char lag_ph[AB_LAG];   // frame -> phase it was counted in (the GPU time comes later)
} uit_ab;
// TOTK_AB: the setting's key (above); unknown or empty: AB_NONE
static inline int uit_ab_parse(const char *e) {
    if (!e || !*e) return AB_NONE;
    for (int k = 1; k < AB_KNOBS; k++) if (!strcmp(e, uit_ab_key[k])) return k;
    return AB_NONE;
}
static inline void uit_ab_init(uit_ab *a, int knob, int a_val, const char *phase_s, const char *phases) {
    memset(a, 0, sizeof *a);
    a->knob = knob; a->a_val = a_val != 0;
    int s = phase_s && *phase_s ? atoi(phase_s) : 30, n = phases && *phases ? atoi(phases) : 8;
    if (s < 5) s = 5; if (s > 600) s = 600;
    if (n < 2) n = 2; if (n > AB_MAXPH) n = AB_MAXPH; n &= ~1;
    a->ph_ns = (uint64_t)s * 1000000000ull; a->nph = n; a->phase = -1;
    for (int i = 0; i < AB_LAG; i++) a->lag_ph[i] = -1;
}
static inline int uit_ab_value(const uit_ab *a, int phase) { return phase & 1 ? !a->a_val : a->a_val; }
// At a present (now ns): frame f took fr_ms, the frame thread was blocked blk_ms in it. Returns the value to set now,
// or -1 for no change. *ended: the phase that just ended (-1 none).
static inline int uit_ab_frame(uit_ab *a, uint64_t now, uint64_t f, double fr_ms, double blk_ms, int *ended) {
    *ended = -1;
    if (a->knob == AB_NONE || a->done) return -1;
    if (a->phase < 0) { a->phase = 0; a->t0 = now; return uit_ab_value(a, 0); }
    if (now - a->t0 >= a->ph_ns) {
        *ended = a->phase;
        if (++a->phase >= a->nph) { a->done = 1; return a->a_val; }
        a->t0 = now;
        return uit_ab_value(a, a->phase);
    }
    signed char ph = -1;
    if (now - a->t0 >= (uint64_t)AB_SETTLE_S * 1000000000ull) {
        ab_acc *c = &a->ph[a->phase];
        c->frames++; c->fr += fr_ms; c->fr2 += fr_ms * fr_ms; c->blk += blk_ms;
        ph = (signed char)a->phase;
    }
    a->lag_f[f % AB_LAG] = f; a->lag_ph[f % AB_LAG] = ph;
    return -1;
}
// The GPU time of frame f (known some presents later): to the phase f was counted in
static inline void uit_ab_gpu(uit_ab *a, uint64_t f, double gpu_ms) {
    if (a->lag_f[f % AB_LAG] != f || a->lag_ph[f % AB_LAG] < 0) return;
    ab_acc *c = &a->ph[(int)a->lag_ph[f % AB_LAG]];
    c->gpu += gpu_ms; c->gpu_n++;
}
static inline int uit_ab_fmt_phase(const uit_ab *a, int p, char *o, int cap) {
    const ab_acc *c = &a->ph[p];
    double n = c->frames ? (double)c->frames : 1, m = c->fr / n, sd = c->frames > 1 ? sqrt(fmax(0, c->fr2 / n - m * m)) : 0;
    return snprintf(o, (size_t)cap, "[A/B] %s: phase %d of %d (%c, %s): %llu frames, %.1f FPS, %.2f ms a frame (spread %.2f), GPU %.2f ms, frame thread blocked %.2f ms",
                    uit_ab_key[a->knob], p + 1, a->nph, p & 1 ? 'B' : 'A', uit_ab_value(a, p) ? "on" : "off", (unsigned long long)c->frames,
                    m > 0 ? 1000.0 / m : 0, m, sd, c->gpu_n ? c->gpu / (double)c->gpu_n : 0, c->blk / n);
}
// A and B over the phases that have frames (ms a frame as the mean of the phase means; spread: max - min of them)
typedef struct { int n; double ms, fps, gpu, blk, lo, hi; } ab_side;
static inline void uit_ab_side(const uit_ab *a, int b, int upto, ab_side *s) {
    memset(s, 0, sizeof *s); s->lo = 1e9;
    for (int p = b; p < upto; p += 2) {
        const ab_acc *c = &a->ph[p];
        if (!c->frames) continue;
        double m = c->fr / (double)c->frames;
        s->n++; s->ms += m; s->gpu += c->gpu_n ? c->gpu / (double)c->gpu_n : 0; s->blk += c->blk / (double)c->frames;
        if (m < s->lo) s->lo = m; if (m > s->hi) s->hi = m;
    }
    if (s->n) { s->ms /= s->n; s->gpu /= s->n; s->blk /= s->n; s->fps = 1000.0 / s->ms; } else s->lo = 0;
}
static inline int uit_ab_fmt_summary(const uit_ab *a, char *o, int cap) {
    int upto = a->done ? a->nph : a->phase;   // finished phases only
    ab_side A, B; uit_ab_side(a, 0, upto, &A); uit_ab_side(a, 1, upto, &B);
    if (!A.n || !B.n)
        return snprintf(o, (size_t)cap, "[A/B] %s (%s): not enough finished phases yet (A %d, B %d)", uit_ab_key[a->knob], uit_ab_what[a->knob], A.n, B.n);
    double d = B.ms - A.ms, spread = fmax(A.hi - A.lo, B.hi - B.lo);
    return snprintf(o, (size_t)cap, "[A/B] %s (%s) summary over %d + %d phases: A (%s) %.1f FPS, %.2f ms, GPU %.2f ms, blocked %.2f ms; B (%s) %.1f FPS, %.2f ms, "
                    "GPU %.2f ms, blocked %.2f ms; B - A %+.2f ms a frame (%+.2f GPU, %+.2f blocked); phases of one side differ by up to %.2f ms%s",
                    uit_ab_key[a->knob], uit_ab_what[a->knob], A.n, B.n, a->a_val ? "on" : "off", A.fps, A.ms, A.gpu, A.blk, a->a_val ? "off" : "on", B.fps,
                    B.ms, B.gpu, B.blk, d, B.gpu - A.gpu, B.blk - A.blk, spread, fabs(d) <= spread ? " (within that: no clear difference)" : "");
}
#endif
