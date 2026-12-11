// [UIT 0526] Thread budget and emulation layers (TOTK_CRITPATH, with the [critical path] lines every 300 frames).
//
// Thread budget: at each present the frame thread takes, for the frame interval just ended (present to present), each
// thread's "occupied" time: the interval less its own measured waits for other threads, for work or for the GPU.
//   - frame thread (acquires / presents): less its waits for game threads (core, blocking, sleeps, yields: threads.c
//     t_tw), for the translation thread (fence waits until replayed, queue drains), for the GPU (the rest of the fence
//     waits, behind an image's last present) and the frame-rate limit sleep;
//   - the game's main thread: less its core, blocking, sleep and yield waits;
//   - the translation thread: less waiting for submissions (idle) and for the other recording threads' chunks;
//   - each recording thread: less waiting for chunks.
// Beside it, the time each was on a CPU (Windows' thread cycle count, at the TSC rate): occupied but not on a CPU is
// time Windows ran something else on its CPU (or a wait not measured here). The translation and recording figures are
// counted when a submission or chunk ends, so a frame may get a little of its neighbour's work; values are clamped to
// the interval. A frame is "limited by" the most occupied thread when it is occupied for at least 90% of the frame (a
// pipeline runs at the pace of its busiest stage); "none" means every thread waited for 10% or more of the frame (on
// the GPU, the frame-rate limit or each other). Pure functions here; tools/tests/test_tbud.c checks them.
//
// Emulation layers: CPU time a frame of the work that exists only because the game was written for the Switch, by the
// kind of thread that did it (game threads, the translation thread, the recording threads), so that native
// replacements can be ranked: memory pool copies brought up to date at a submission's start (shadow_presync) and from
// draws, of which write-watch scans; GPU writes copied back to game memory at a submission's end (shadow_writeback);
// NVN command lists copied into their callers (CallCommands / CopyCommands); texture bytes gathered from virtual pools.
// Each is timed with the TSC where it already happens (two reads per call), only while TOTK_CRITPATH is on.
#pragma once
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { TB_FRAME, TB_MAIN, TB_X, TB_REC0, TB_MAXREC = 8, TB_N = TB_REC0 + TB_MAXREC };   // threads (TB_REC0 + w: recording thread w)
enum { TBL_FRAME, TBL_MAIN, TBL_X, TBL_REC, TBL_NONE, TBL_N };                         // what limited a frame
enum { TBW_GAME, TBW_X, TBW_GPU, TBW_PACE, TBW_N };                                    // the frame thread's waits
enum { TBM_CORE, TBM_BLOCK, TBM_SLEEP, TBM_YIELD, TBM_N };                             // the main thread's
enum { TBX_IDLE, TBX_REC, TBX_SLOT, TBX_N };   // the translation thread's: submissions, recording threads, a free command slot (GPU)
enum { LAY_PRESYNC, LAY_LATESYNC, LAY_WWSCAN, LAY_WB, LAY_CALLCMD, LAY_VPOOL, LAY_N };
enum { LAYC_GAME, LAYC_X, LAYC_REC, LAYC_N };
static const char *const uit_lay_name[LAY_N] = {"pool copies at a submission's start (presync)", "pool syncs and GPU-write notes from draws (exclusive pools lock)",
                                                 "of both: write-watch scans", "copy back to game memory (shadow_writeback)",
                                                 "NVN command lists copied into callers (CallCommands / CopyCommands)",
                                                 "texture bytes gathered from virtual pools"};

// One frame interval, ms; a value < 0: not known this frame.
typedef struct {
    double w;
    double ft[TBW_N];                // the frame thread's waits (ft[0] < 0: frame thread changed, not counted)
    double mn[TBM_N];                // mn[0] < 0: no main thread figures
    double x[TBX_N];                 // x[0] < 0: no translation thread
    int nrec;                        // recording threads besides the translation thread (TB_REC0 + 1 ..)
    double rec_idle[TB_MAXREC];      // [w], w = 1 .. nrec
    double cpu[TB_N];                // on a CPU, < 0 unknown
} uit_tb_in;
typedef struct {
    double frames, w, ft[TBW_N], mn[TBM_N], x[TBX_N];
    double occ[TB_N], cpu[TB_N], rec_occ_max, rec_cpu_max;
    double n_ft, n_mn, n_x, n_cpu[TB_N];   // frames with that figure
    double lim[TBL_N];
    int nrec;
} uit_tb_acc;

static inline double uit_tb_clamp(double v, double w) { return v < 0 ? 0 : v > w ? w : v; }
static inline double uit_tb_left(double w, const double *v, int n) {   // w less the waits, clamped
    double s = 0;
    for (int i = 0; i < n; i++) s += v[i] > 0 ? v[i] : 0;
    return uit_tb_clamp(w - s, w);
}
// The frame's occupied time per thread (occ[TB_N], < 0 not known) and what limited it (TBL_*).
static inline int uit_tb_frame_occ(const uit_tb_in *in, double occ[TB_N]) {
    for (int i = 0; i < TB_N; i++) occ[i] = -1;
    if (!(in->w > 0)) return -1;
    double w = in->w;
    if (in->ft[0] >= 0) occ[TB_FRAME] = uit_tb_left(w, in->ft, TBW_N);
    if (in->mn[0] >= 0) occ[TB_MAIN] = uit_tb_left(w, in->mn, TBM_N);
    if (in->x[0] >= 0) occ[TB_X] = uit_tb_left(w, in->x, TBX_N);
    for (int k = 1; k <= in->nrec && k < TB_MAXREC; k++) occ[TB_REC0 + k] = in->rec_idle[k] >= 0 ? uit_tb_left(w, &in->rec_idle[k], 1) : -1;
    int best = TBL_NONE; double bv = -1;
    const int map[4] = {TBL_FRAME, TBL_MAIN, TBL_X, TBL_REC};
    for (int i = 0; i < TB_N; i++) {
        if (occ[i] < 0) continue;
        int c = map[i < TB_REC0 ? i : 3];
        if (occ[i] > bv) { bv = occ[i]; best = c; }
    }
    return bv >= 0.9 * w ? best : TBL_NONE;
}
static inline void uit_tb_add(uit_tb_acc *a, const uit_tb_in *in) {
    double occ[TB_N];
    int lim = uit_tb_frame_occ(in, occ);
    if (lim < 0) return;
    a->frames += 1; a->w += in->w; a->lim[lim] += 1;
    if (in->nrec > a->nrec) a->nrec = in->nrec < TB_MAXREC - 1 ? in->nrec : TB_MAXREC - 1;
    if (occ[TB_FRAME] >= 0) { a->n_ft += 1; for (int i = 0; i < TBW_N; i++) a->ft[i] += uit_tb_clamp(in->ft[i], in->w); }
    if (occ[TB_MAIN] >= 0) { a->n_mn += 1; for (int i = 0; i < TBM_N; i++) a->mn[i] += uit_tb_clamp(in->mn[i], in->w); }
    if (occ[TB_X] >= 0) { a->n_x += 1; for (int i = 0; i < TBX_N; i++) a->x[i] += uit_tb_clamp(in->x[i], in->w); }
    double rmax = -1, rcpu = -1;
    for (int i = 0; i < TB_N; i++) {
        if (occ[i] >= 0) a->occ[i] += occ[i];
        if (in->cpu[i] >= 0) { a->cpu[i] += uit_tb_clamp(in->cpu[i], in->w); a->n_cpu[i] += 1; }
        if (i > TB_REC0 && occ[i] > rmax) { rmax = occ[i]; rcpu = in->cpu[i]; }
    }
    if (rmax >= 0) { a->rec_occ_max += rmax; if (rcpu >= 0) a->rec_cpu_max += uit_tb_clamp(rcpu, in->w); }
}
static inline int uit_tb_cat(char *b, int cap, int o, const char *fmt, double v0, double v1, double v2) {
    if (o < 0 || o >= cap) return o;
    int n = snprintf(b + o, (size_t)(cap - o), fmt, v0, v1, v2);
    return n < 0 ? o : o + n >= cap ? cap - 1 : o + n;
}
// The lines (ms a frame, averages over the frames counted): out1 the threads, out2 the limiting counts.
static inline void uit_tb_format(const uit_tb_acc *a, char *out1, int cap1, char *out2, int cap2) {
    out1[0] = out2[0] = 0;
    if (!(a->frames > 0)) return;
    double nf = a->frames;
    int o = 0;
#define AV(v, n) ((n) > 0 ? (v) / (n) : 0.0)
#define CPU(i) (a->n_cpu[i] > 0 ? a->cpu[i] / a->n_cpu[i] : -1.0)
    o = uit_tb_cat(out1, cap1, o, "frame %.2f ms; frame thread occupied %.2f (on a CPU %.2f)", a->w / nf, AV(a->occ[TB_FRAME], a->n_ft), CPU(TB_FRAME));
    o = uit_tb_cat(out1, cap1, o, ", waiting for game threads %.2f, the translation thread %.2f, the GPU %.2f", AV(a->ft[TBW_GAME], a->n_ft),
                   AV(a->ft[TBW_X], a->n_ft), AV(a->ft[TBW_GPU], a->n_ft));
    o = uit_tb_cat(out1, cap1, o, ", the frame-rate limit %.2f; main thread occupied %.2f (on a CPU %.2f)", AV(a->ft[TBW_PACE], a->n_ft),
                   AV(a->occ[TB_MAIN], a->n_mn), CPU(TB_MAIN));
    o = uit_tb_cat(out1, cap1, o, ", core waits %.2f, blocking %.2f, sleeps + yields %.2f", AV(a->mn[TBM_CORE], a->n_mn), AV(a->mn[TBM_BLOCK], a->n_mn),
                   AV(a->mn[TBM_SLEEP] + a->mn[TBM_YIELD], a->n_mn));
    o = uit_tb_cat(out1, cap1, o, "; translation thread occupied %.2f (on a CPU %.2f), waiting for submissions %.2f", AV(a->occ[TB_X], a->n_x), CPU(TB_X),
                   AV(a->x[TBX_IDLE], a->n_x));
    o = uit_tb_cat(out1, cap1, o, ", for the recording threads %.2f, for a free command slot %.2f", AV(a->x[TBX_REC], a->n_x), AV(a->x[TBX_SLOT], a->n_x), 0);
    if (a->nrec > 0) {
        double s = 0, c = 0; int cn = 0;
        for (int k = 1; k <= a->nrec; k++) { s += a->occ[TB_REC0 + k]; if (a->n_cpu[TB_REC0 + k] > 0) { c += a->cpu[TB_REC0 + k] / a->n_cpu[TB_REC0 + k]; cn++; } }
        o = uit_tb_cat(out1, cap1, o, "; recording threads (%.0f): the busiest of each frame occupied %.2f (on a CPU %.2f)", a->nrec, a->rec_occ_max / nf,
                       a->rec_cpu_max / nf);
        o = uit_tb_cat(out1, cap1, o, ", all together occupied %.2f (on a CPU %.2f)", s / nf, cn ? c : -1.0, 0);
    }
    o = 0;
    o = uit_tb_cat(out2, cap2, o, "%.0f frames: the frame thread %.0f, the main thread %.0f", nf, a->lim[TBL_FRAME], a->lim[TBL_MAIN]);
    o = uit_tb_cat(out2, cap2, o, ", the translation thread %.0f, a recording thread %.0f, none (every thread waited 10%% or more: the GPU, the "
                   "frame-rate limit or each other) %.0f", a->lim[TBL_X], a->lim[TBL_REC], a->lim[TBL_NONE]);
#undef AV
#undef CPU
}
// Emulation layers over the window: ns[LAY_N][LAYC_N] -> "name: game threads a, translation thread b, recording
// threads c ms" for the ones not 0, largest first (ranked by their sum), ms a frame.
static inline void uit_lay_format(const double ms[LAY_N][LAYC_N], char *out, int cap) {
    out[0] = 0;
    int ord[LAY_N], o = 0;
    double tot[LAY_N];
    for (int i = 0; i < LAY_N; i++) { ord[i] = i; tot[i] = ms[i][0] + ms[i][1] + ms[i][2]; }
    for (int i = 1; i < LAY_N; i++) for (int j = i; j > 0 && tot[ord[j]] > tot[ord[j - 1]]; j--) { int t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t; }
    for (int r = 0; r < LAY_N; r++) {
        int i = ord[r];
        if (!(tot[i] > 0)) continue;
        if (o > 0 && o < cap - 2) { out[o++] = ';'; out[o++] = ' '; out[o] = 0; }
        int n = snprintf(out + o, (size_t)(cap - o), "%s %.3f (game and other threads %.3f, translation %.3f, recording %.3f)", uit_lay_name[i], tot[i],
                         ms[i][LAYC_GAME], ms[i][LAYC_X], ms[i][LAYC_REC]);
        if (n < 0) break;
        o = o + n >= cap ? cap - 1 : o + n;
    }
    if (!o) snprintf(out, (size_t)cap, "none measured");
}
#ifndef UIT_TBUD_PURE   // the counters (uit_prof.c), for the sites
extern _Atomic uint64_t uit_lay_tk[LAY_N][LAYC_N], uit_lay_ns[LAY_N][LAYC_N];   // TSC ticks / ns (sites with their own clock)
extern int uit_cp_level;
int uit_cp_init(void);
extern __thread int uit_tb_cls;   // LAYC_* of this thread (uit_tb_register)
void uit_tb_register(int who);    // TB_*: this thread is that one (its handle kept for its cycle count)
static inline uint64_t uit_lay_t0(void) { int v = uit_cp_level; if (v < 0) v = uit_cp_init(); return v ? __builtin_ia32_rdtsc() : 0; }
static inline void uit_lay_add(int layer, uint64_t t0) {
    if (t0) atomic_fetch_add_explicit(&uit_lay_tk[layer][uit_tb_cls], __builtin_ia32_rdtsc() - t0, memory_order_relaxed);
}
static inline void uit_lay_add_ns(int layer, uint64_t ns) {
    int v = uit_cp_level; if (v < 0) v = uit_cp_init();
    if (v) atomic_fetch_add_explicit(&uit_lay_ns[layer][uit_tb_cls], ns, memory_order_relaxed);
}
#endif
