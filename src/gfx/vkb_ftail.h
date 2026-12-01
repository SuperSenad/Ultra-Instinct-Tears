// [UIT 0469] TOTK_SYNC_LOG: what the game's blocked fence waits carried, by frame length. The 1-2 ms tail of slow frames
// (18-19 ms at a 60 FPS target, where most frames take 16.7) did not follow the long-wait counts of the UIT 0441 /
// 0449 lines, which add every wait of 300 frames together. Here each blocked fence wait is added to the frame it ran
// in, with the rule's answer (fe_rule / FE_B_*: why it could not have ended early, vkb_fwait.h) and the flags of its
// submission's record (FW_*); 8 presents later, once the frame's length is known (hle_nvn.c hitch_end), the frame goes
// to one band: under FT_EDGE0 ms, FT_EDGE0..FT_EDGE1 (the tail) or over FT_EDGE1. Every 300 frames one line per band
// with frames: their blocked fence ms a frame, by reason and by flag, and the share of frames with each flag.
// No Vulkan or threads here: tools/tests/test_ftail.c.
#ifndef VKB_FTAIL_H
#define VKB_FTAIL_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "vkb_fwait.h"

#define FT_EDGE0 17.5
#define FT_EDGE1 20.5
enum { FT_BANDS = 3, FT_FLAGS = 8, FT_WHY = FE_N + 1 };   // FT_WHY: FE_* and FE_N (answered before the rules: no record asked)
static const char *const ft_flag_name[FT_FLAGS] = {"GM", "IWB", "VIS", "WB", "OQ", "NVF", "POSTS", "WBV"};
static const char *const ft_why_name[FT_WHY] = {"could-end", "could-end-vis", "no-record", "gpu-memory", "image-copy-back", "occlusion",
                                                "shadow-check", "buffer-copy-back", "retiring", "cut-short", "unasked"};
typedef struct { uint64_t f; uint64_t ns, why_ns[FT_WHY], flag_ns[FT_FLAGS]; uint32_t n, flag_any; } ft_frame;
static inline void ft_frame_add(ft_frame *a, uint64_t f, uint64_t d, int why, int have, uint64_t flags) {
    if (a->f != f) { memset(a, 0, sizeof *a); a->f = f; }
    a->n++; a->ns += d;
    a->why_ns[why >= 0 && why < FT_WHY ? why : FE_N] += d;
    if (!have) return;
    for (int b = 0; b < FT_FLAGS; b++) if (flags >> b & 1) { a->flag_ns[b] += d; a->flag_any |= 1u << b; }
}
typedef struct {
    uint64_t frames[FT_BANDS], waits[FT_BANDS], ns[FT_BANDS], why_ns[FT_BANDS][FT_WHY], flag_ns[FT_BANDS][FT_FLAGS], flag_frames[FT_BANDS][FT_FLAGS];
    double fr_ms[FT_BANDS];
} ft_win;
static inline int ft_band(double fr_ms) { return fr_ms < FT_EDGE0 ? 0 : fr_ms < FT_EDGE1 ? 1 : 2; }
// frame f ended fr_ms long; a: its waits (a->f != f: none blocked)
static inline void ft_frame_end(ft_win *w, uint64_t f, double fr_ms, const ft_frame *a) {
    int b = ft_band(fr_ms);
    w->frames[b]++; w->fr_ms[b] += fr_ms;
    if (a->f != f) return;
    w->waits[b] += a->n; w->ns[b] += a->ns;
    for (int i = 0; i < FT_WHY; i++) w->why_ns[b][i] += a->why_ns[i];
    for (int i = 0; i < FT_FLAGS; i++) { w->flag_ns[b][i] += a->flag_ns[i]; w->flag_frames[b][i] += a->flag_any >> i & 1; }
}
// one line for band b ("" when it had no frames); returns the length
static inline int ft_fmt(const ft_win *w, int b, uint64_t frame, char *o, int cap) {
    o[0] = 0;
    if (!w->frames[b] || cap < 64) return 0;
    double nf = (double)w->frames[b];
    static const char *const band[FT_BANDS] = {"under 17.5 ms", "17.5-20.5 ms", "over 20.5 ms"};
    int n = snprintf(o, (size_t)cap, "[UIT 0469] fence waits in frames %s through frame %llu: %llu frames (%.2f ms on average), %.2f blocked waits "
                     "and %.2f ms blocked a frame; by reason (ms a frame):", band[b], (unsigned long long)frame, (unsigned long long)w->frames[b],
                     w->fr_ms[b] / nf, (double)w->waits[b] / nf, (double)w->ns[b] / 1e6 / nf);
    for (int i = 0; i < FT_WHY && n < cap; i++)
        if (w->why_ns[b][i]) n += snprintf(o + n, (size_t)(cap - n), " %s %.2f", ft_why_name[i], (double)w->why_ns[b][i] / 1e6 / nf);
    if (n < cap) n += snprintf(o + n, (size_t)(cap - n), "; by submission flag (ms a frame / share of frames):");
    for (int i = 0; i < FT_FLAGS && n < cap; i++)
        if (w->flag_frames[b][i])
            n += snprintf(o + n, (size_t)(cap - n), " %s %.2f/%.0f%%", ft_flag_name[i], (double)w->flag_ns[b][i] / 1e6 / nf, 100.0 * (double)w->flag_frames[b][i] / nf);
    return n < cap ? n : cap - 1;
}
#endif
