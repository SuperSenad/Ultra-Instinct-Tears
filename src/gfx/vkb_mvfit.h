// [UIT 0464, 0465] Does a render target of the game hold motion vectors, and how are they encoded?
//
// The game is not known to write motion vectors (on the Switch it anti-aliases with FXAA and enlarges with FSR 1), so
// DLSS gets camera-only vectors from depth and the camera (dlss_mv.comp): anything that moves by itself gets the
// camera's motion. This header decides, from samples taken in the game itself, whether one of the game's two-channel
// targets agrees with those camera vectors on the still world while the camera moves: then it is a motion buffer,
// and its encoding is measured, not assumed (pixels, UV or NDC; either sign; axes swapped; a bias such as 0.5 in a
// unorm target; a "nothing moved here" clear value when it holds moving objects only).
//
// The GPU (dlss_mvstat.comp) takes MVF_N samples a frame on a grid: the candidate's two channels (cx, cy) and the
// camera motion in render pixels, previous minus current (mx, my). Per frame and axis, a robust straight-line fit
// c = a * m + b; per candidate, the frames are summed and judged:
//   confirmed: >= MVF_MIN_FRAMES frames that move along that axis, >= 80 % of them fit (r >= 0.95, >= 60 % of the
//              samples within the fit), and a steady scale (spread of a under 10 %); one axis order in >= 90 % of them;
//              and >= MVF_MIN_STILL frames with a still camera on which the candidate is flat (its spread under a
//              quarter pixel through the fit): a target holding screen positions also follows the camera motion
//              while walking straight ahead, but it is not flat when nothing moves;
//   rejected:  as many frames, under 30 % fit (or still undecided after MVF_MAX_FRAMES).
// Samples away from the fit are moving objects (or other garbage); dlss_mv.comp uses the game's value only there
// (more than MVF_MERGE_PX from the camera motion), so the still world keeps the exact camera vectors.
// Pure C (no Vulkan): tools/tests/test_mvfit.c.
#ifndef VKB_MVFIT_H
#define VKB_MVFIT_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vkb_mvprobe.h"   // mvp_fmt_name

enum { MVF_GX = 64, MVF_GY = 36, MVF_N = MVF_GX * MVF_GY, MVF_MIN_FRAMES = 30, MVF_MAX_FRAMES = 600, MVF_CANDS = 8, MVF_MIN_STILL = 10 };
#define MVF_MIN_SPREAD 1.5     // render pixels: the camera motion must vary this much along an axis to judge it
#define MVF_STILL 0.25         // render pixels: a still camera (spread and mean motion under this)
#define MVF_MERGE_PX 0.75f     // dlss_mv.comp: the game's value where it differs from the camera motion by more

typedef struct { float cx, cy, mx, my; } mvf_s;
typedef struct { int ok; double a, b, r, inl, spread; } mvf_axis;      // c = a * m + b
// per frame, both axis orders: h[0] straight (cx follows mx, cy follows my), h[1] swapped (cy follows mx, cx follows my).
// They are judged apart over the frames: when the camera moves along a slant (mx and my both proportional to the
// depth), one frame cannot tell them apart, but only the right one keeps a steady scale.
typedef struct {
    mvf_axis h[2][2];            // [order][axis]: axis 0 against mx, 1 against my
    double mad[2][2];            // [order][axis]: robust spread (1.4826 MAD) of the channel the axis uses
    int has_clear; float clear_x, clear_y; double clear_share;
    int n;                       // finite samples
    int still;                   // the camera did not move (spreads and mean motion under MVF_STILL)
} mvf_fit;

// NVN formats looked at (src/gfx/vkb_mvprobe.h names): two channels, or four (both pairs), 8..32 bits, not integer
static inline int mvf_format(uint32_t f) {
    return f == 0x11 || f == 0x13 || f == 0x16 || f == 0x12 || f == 0x0D || f == 0x0E || f == 0x29 || f == 0x2A || f == 0x2E;
}
static inline int mvf_pairs(uint32_t f) { return f == 0x29 || f == 0x2A || f == 0x2E ? 2 : 1; }

static int mvf__cmp_s(const void *a, const void *b) {
    const mvf_s *p = (const mvf_s *)a, *q = (const mvf_s *)b;
    if (p->cx != q->cx) return p->cx < q->cx ? -1 : 1;
    if (p->cy != q->cy) return p->cy < q->cy ? -1 : 1;
    return 0;
}
static int mvf__cmp_d(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

static inline double mvf__median(double *v, int n) { qsort(v, (size_t)n, sizeof *v, mvf__cmp_d); return v[n / 2]; }

// one axis: c[i * stride] against m[i * stride] over the samples with use[i]; robust (samples beyond 3 robust sigmas of
// the fit, moving objects or not motion at all, are left out, three rounds)
static inline void mvf_fit_axis(const float *c, const float *m, int stride, const unsigned char *use, int n, mvf_axis *o) {
    static __thread double res[MVF_N];
    memset(o, 0, sizeof *o);
    double sm = 0, sc = 0, smm = 0, scm = 0; int k = 0;
    for (int i = 0; i < n; i++) if (use[i]) { double x = m[i * stride], y = c[i * stride]; sm += x; sc += y; smm += x * x; scm += x * y; k++; }
    if (k < 32) return;
    double vm = smm / k - (sm / k) * (sm / k);
    o->spread = sqrt(vm > 0 ? vm : 0);
    if (o->spread < MVF_MIN_SPREAD) return;
    double a = (scm / k - (sm / k) * (sc / k)) / vm, b = sc / k - a * sm / k;
    for (int pass = 0; pass < 3; pass++) {
        int j = 0;
        for (int i = 0; i < n; i++) if (use[i]) res[j++] = fabs(c[i * stride] - (a * m[i * stride] + b));
        double thr = fmax(3 * 1.4826 * mvf__median(res, k), 1e-6 * fmax(fabs(a), 1e-6));
        double sm2 = 0, sc2 = 0, smm2 = 0, scc2 = 0, scm2 = 0; int q = 0;
        for (int i = 0; i < n; i++) if (use[i] && fabs(c[i * stride] - (a * m[i * stride] + b)) <= thr) {
            double x = m[i * stride], y = c[i * stride]; sm2 += x; sc2 += y; smm2 += x * x; scc2 += y * y; scm2 += x * y; q++;
        }
        if (q < 16) return;
        double v = smm2 / q - (sm2 / q) * (sm2 / q), vc = scc2 / q - (sc2 / q) * (sc2 / q), cv = scm2 / q - (sm2 / q) * (sc2 / q);
        if (v <= 1e-12) return;
        a = cv / v; b = sc2 / q - a * sm2 / q;
        o->r = vc > 0 ? cv / sqrt(v * vc) : (fabs(a) < 1e-12 ? 0 : 1);
        o->inl = (double)q / k;
    }
    o->a = a; o->b = b; o->ok = isfinite(a) && isfinite(b) && fabs(a) > 1e-9;
}

static inline int mvf__finite(const mvf_s *s) { return isfinite(s->cx) && isfinite(s->cy) && isfinite(s->mx) && isfinite(s->my); }

// one frame's samples
static inline void mvf_fit_frame(const mvf_s *s, int n, mvf_fit *f) {
    memset(f, 0, sizeof *f);
    if (n <= 0 || n > MVF_N) return;
    static __thread mvf_s srt[MVF_N];
    static __thread unsigned char use[MVF_N];
    static __thread double tmp[MVF_N];
    int k = 0;
    for (int i = 0; i < n; i++) { use[i] = (unsigned char)mvf__finite(&s[i]); if (use[i]) srt[k++] = s[i]; }
    f->n = k;
    if (k < 64) return;
    // the camera's motion: still?
    double sx = 0, sy = 0, sxx = 0, syy = 0;
    for (int i = 0; i < k; i++) { sx += srt[i].mx; sy += srt[i].my; sxx += srt[i].mx * srt[i].mx; syy += srt[i].my * srt[i].my; }
    double mx = sx / k, my = sy / k, dx = sqrt(fmax(sxx / k - mx * mx, 0)), dy = sqrt(fmax(syy / k - my * my, 0));
    f->still = dx < MVF_STILL && dy < MVF_STILL && fabs(mx) < MVF_STILL && fabs(my) < MVF_STILL;
    // the channels' spread (all finite samples, a clear value too: a still world reads it there)
    for (int ch = 0; ch < 2; ch++) {
        for (int i = 0; i < k; i++) tmp[i] = ch ? srt[i].cy : srt[i].cx;
        double med = mvf__median(tmp, k);
        for (int i = 0; i < k; i++) tmp[i] = fabs((ch ? srt[i].cy : srt[i].cx) - med);
        double mad = 1.4826 * mvf__median(tmp, k);
        f->mad[0][ch] = mad;        // straight: axis ch uses channel ch
        f->mad[1][ch ^ 1] = mad;    // swapped: axis 0 uses cy, axis 1 uses cx
    }
    if (f->still) return;
    // a value repeated exactly on many samples while the camera motion varies: the "nothing moved here" clear value
    qsort(srt, (size_t)k, sizeof *srt, mvf__cmp_s);
    int best = 0, bi = 0;
    for (int i = 0, j; i < k; i = j) {
        for (j = i + 1; j < k && srt[j].cx == srt[i].cx && srt[j].cy == srt[i].cy; j++) {}
        if (j - i > best) { best = j - i; bi = i; }
    }
    if (best >= k / 5) {
        double ax = 0, axx = 0, ay = 0, ayy = 0;
        for (int i = bi; i < bi + best; i++) { ax += srt[i].mx; axx += srt[i].mx * srt[i].mx; ay += srt[i].my; ayy += srt[i].my * srt[i].my; }
        double vx = axx / best - (ax / best) * (ax / best), vy = ayy / best - (ay / best) * (ay / best);
        if (sqrt(fmax(vx, 0)) >= MVF_MIN_SPREAD || sqrt(fmax(vy, 0)) >= MVF_MIN_SPREAD) {
            f->has_clear = 1; f->clear_x = srt[bi].cx; f->clear_y = srt[bi].cy; f->clear_share = (double)best / k;
            for (int i = 0; i < n; i++) if (use[i] && s[i].cx == f->clear_x && s[i].cy == f->clear_y) use[i] = 0;
        }
    }
    mvf_fit_axis(&s[0].cx, &s[0].mx, 4, use, n, &f->h[0][0]);
    mvf_fit_axis(&s[0].cy, &s[0].my, 4, use, n, &f->h[0][1]);
    mvf_fit_axis(&s[0].cy, &s[0].mx, 4, use, n, &f->h[1][0]);
    mvf_fit_axis(&s[0].cx, &s[0].my, 4, use, n, &f->h[1][1]);
}

static inline int mvf_axis_good(const mvf_axis *a) { return a->ok && fabs(a->r) >= 0.95 && a->inl >= 0.6; }

typedef struct {
    uint64_t key;                 // the texture's serial * 2 + the channel pair
    uint32_t fmt, w, h;           // NVN format and size (for the log)
    int used[2][2], good[2][2];   // [order][axis] frames that move along the axis / of them, frames that fit
    double sa[2][2], saa[2][2], sb[2][2];   // sums over the good frames
    int still; double smad[2][2]; // still-camera frames and the sum of their channel spreads
    int moving, clear_votes;      // moving frames / of them, with a clear value
    float clear_x, clear_y;
    int state;                    // 0 undecided, 1 confirmed, -1 rejected, -2 confirmed and later lost
    int order;                    // the axis order judged right (when confirmed): 1 swapped
    int recent_used, recent_good; // since confirmed: the last frames, for the lost check
    int said;                     // log lines written about it
} mvf_cand;

static inline void mvf_add(mvf_cand *c, const mvf_fit *f) {
    if (f->still) {
        c->still++;
        for (int o = 0; o < 2; o++) for (int i = 0; i < 2; i++) c->smad[o][i] += f->mad[o][i];
        return;
    }
    if (f->n < 64) return;
    c->moving++;
    if (f->has_clear) { c->clear_votes++; c->clear_x = f->clear_x; c->clear_y = f->clear_y; }
    for (int o = 0; o < 2; o++) for (int i = 0; i < 2; i++) {
        const mvf_axis *ax = &f->h[o][i];
        if (!ax->ok && ax->spread < MVF_MIN_SPREAD) continue;   // the camera did not move along it
        c->used[o][i]++;
        int g = mvf_axis_good(ax);
        if (g) { c->good[o][i]++; c->sa[o][i] += ax->a; c->saa[o][i] += ax->a * ax->a; c->sb[o][i] += ax->b; }
        if (c->state == 1 && o == c->order) { c->recent_used++; c->recent_good += g; }
    }
}

// an axis order that meets every test (1), clearly fails (-1), or neither yet (0)
static inline int mvf__order_ok(const mvf_cand *c, int o) {
    int bad = 0, fine = 1;
    for (int i = 0; i < 2; i++) {
        int u = c->used[o][i], g = c->good[o][i];
        if (u >= MVF_MIN_FRAMES && g * 10 < u * 3) bad = 1;
        if (u < MVF_MIN_FRAMES || g * 10 < u * 8 || !g) { fine = 0; continue; }
        double m = c->sa[o][i] / g, v = c->saa[o][i] / g - m * m;
        if (sqrt(fmax(v, 0)) > 0.1 * fabs(m)) { fine = 0; if (u >= MVF_MIN_FRAMES) bad = 1; }   // the scale is not steady
        else if (c->still >= MVF_MIN_STILL && c->smad[o][i] / c->still > 0.25 * fabs(m)) { fine = 0; bad = 1; }   // not flat when still
    }
    if (c->still < MVF_MIN_STILL) fine = 0;
    return fine ? 1 : bad ? -1 : 0;
}

// the verdict after the frames so far (changes c->state); 1 when it changed
static inline int mvf_judge(mvf_cand *c) {
    int old = c->state;
    if (c->state == 1) {   // confirmed: lost when under half of the recent frames fit
        if (c->recent_used >= 2 * MVF_MIN_FRAMES) {
            if (c->recent_good * 2 < c->recent_used) c->state = -2;
            c->recent_used = c->recent_good = 0;
        }
        return c->state != old;
    }
    if (c->state) return 0;
    int s0 = mvf__order_ok(c, 0), s1 = mvf__order_ok(c, 1);
    if (s0 == 1 && s1 != 1) { c->state = 1; c->order = 0; }
    else if (s1 == 1 && s0 != 1) { c->state = 1; c->order = 1; }
    else if ((s0 == -1 && s1 == -1) || c->moving >= MVF_MAX_FRAMES) c->state = -1;
    return c->state != old;
}

// what dlss_mv.comp needs to turn the candidate into render pixels (previous minus current): u = (cx - b0) / a0,
// v = (cy - b1) / a1, motion = swap ? (v, u) : (u, v); the clear value is skipped
typedef struct { float a0, b0, a1, b1; int swap, has_clear; float clear_x, clear_y; } mvf_use;
static inline int mvf_use_of(const mvf_cand *c, mvf_use *u) {
    int o = c->order;
    if (c->state != 1 || !c->good[o][0] || !c->good[o][1]) return 0;
    // the fits: axis 0 is the channel against mx; in the swapped order that is cy, so cx's own fit is axis 1
    int ix = o ? 1 : 0, iy = o ? 0 : 1;   // fits of cx and cy
    u->a0 = (float)(c->sa[o][ix] / c->good[o][ix]); u->b0 = (float)(c->sb[o][ix] / c->good[o][ix]);
    u->a1 = (float)(c->sa[o][iy] / c->good[o][iy]); u->b1 = (float)(c->sb[o][iy] / c->good[o][iy]);
    u->swap = o;
    u->has_clear = c->clear_votes * 2 > c->moving; u->clear_x = c->clear_x; u->clear_y = c->clear_y;
    return u->a0 != 0 && u->a1 != 0 && isfinite(u->a0) && isfinite(u->a1);
}

// the units a scale means, for the log: a * scene size along the axis
static inline const char *mvf_units(double a, uint32_t scene, uint32_t cand, char *buf, size_t n) {
    double k = fabs(a), ws = scene ? scene : 1, ratio = scene && cand ? (double)cand / scene : 1;
    const char *sign = a < 0 ? "current minus previous" : "previous minus current";
    if (fabs(k - 1) < 0.15) snprintf(buf, n, "render pixels, %s", sign);
    else if (ratio < 0.9 && fabs(k - ratio) < 0.15 * ratio) snprintf(buf, n, "its own (smaller) pixels, %s", sign);
    else if (fabs(k * ws - 1) < 0.15) snprintf(buf, n, "UV (0..1 across the picture), %s", sign);
    else if (fabs(k * ws - 2) < 0.3) snprintf(buf, n, "NDC (-1..1 across the picture), %s", sign);
    else snprintf(buf, n, "%.4g per render pixel, %s", a, sign);
    return buf;
}

// one line about a candidate (the verdict, or how far it got)
static inline void mvf_describe(const mvf_cand *c, uint32_t sw, uint32_t sh, char *out, size_t n) {
    char ux[96], uy[96], b[16];
    const char *st = c->state == 1 ? "CONFIRMED as a motion buffer" : c->state == -1 ? "not a motion buffer"
                   : c->state == -2 ? "LOST (was confirmed, then stopped matching the camera)" : "undecided";
    int o = c->state == 1 || c->state == -2 ? c->order : (c->good[1][0] + c->good[1][1] > c->good[0][0] + c->good[0][1]);
    int k = snprintf(out, n, "target %s %ux%u (serial %llu, channels %s): %s; frames moving %d, still %d; fitting x %d of %d, y %d of %d",
                     mvp_fmt_name(c->fmt, b, sizeof b), c->w, c->h, (unsigned long long)(c->key >> 1), (c->key & 1) ? "zw" : "xy", st,
                     c->moving, c->still, c->good[o][0], c->used[o][0], c->good[o][1], c->used[o][1]);
    if (k > 0 && (size_t)k < n && c->good[o][0] && c->good[o][1]) {
        int ix = o ? 1 : 0, iy = o ? 0 : 1;
        double ax = c->sa[o][ix] / c->good[o][ix], ay = c->sa[o][iy] / c->good[o][iy];
        // the first channel measures x motion (straight) or y motion (swapped)
        snprintf(out + k, n - (size_t)k, "; first channel = %.5g * %s motion + %.4g (%s), second = %.5g * %s motion + %.4g (%s)%s",
                 ax, o ? "y" : "x", c->sb[o][ix] / c->good[o][ix], mvf_units(ax, o ? sh : sw, o ? c->h : c->w, ux, sizeof ux),
                 ay, o ? "x" : "y", c->sb[o][iy] / c->good[o][iy], mvf_units(ay, o ? sw : sh, o ? c->w : c->h, uy, sizeof uy),
                 c->clear_votes * 2 > c->moving ? "; holds moving things only (a clear value elsewhere)" : "");
    }
}

static inline mvf_cand *mvf_find(mvf_cand *t, int n, uint64_t key, int add) {
    for (int i = 0; i < n; i++) if (t[i].key == key) return &t[i];
    if (!add) return NULL;
    for (int i = 0; i < n; i++) if (!t[i].key) { memset(&t[i], 0, sizeof t[i]); t[i].key = key; return &t[i]; }
    return NULL;
}
#endif
