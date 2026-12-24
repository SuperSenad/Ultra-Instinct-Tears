// [UIT 0595] Shapes of the button prompts: an outline (lines and cubic curves), its bounds, and its picture with smooth
// edges. Pure code, shared by prompts.c (outlines read from the game's fonts), prompt_live.c (the keyboard and mouse
// prompts) and tools/tests/test_prompt_live.c. y goes up, as in a font. Outsides run one way round, holes the other.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t *op; float *xy; int n, np, cop, cxy, bad; } PShape;   // op: 1 move (1 point), 2 line (1), 3 curve (3)
static inline void ps_free(PShape *s) { free(s->op), free(s->xy), memset(s, 0, sizeof *s); }
static inline void ps_put(PShape *s, int op, const float *p, int k) {
    if (s->n == s->cop) { int c = s->cop ? s->cop * 2 : 64; uint8_t *g = realloc(s->op, (size_t)c); if (!g) { s->bad = 1; return; } s->op = g, s->cop = c; }
    if (s->np + k > s->cxy) { int c = (s->np + k) * 2 + 64; float *g = realloc(s->xy, (size_t)c * 2 * sizeof *g); if (!g) { s->bad = 1; return; } s->xy = g, s->cxy = c; }
    s->op[s->n++] = (uint8_t)op;
    memcpy(s->xy + s->np * 2, p, (size_t)k * 2 * sizeof *p), s->np += k;
}
static inline void ps_move(PShape *s, double x, double y) { float p[2] = {(float)x, (float)y}; ps_put(s, 1, p, 1); }
static inline void ps_line(PShape *s, double x, double y) { float p[2] = {(float)x, (float)y}; ps_put(s, 2, p, 1); }
static inline void ps_curve(PShape *s, double a, double b, double c, double d, double e, double f) {
    float p[6] = {(float)a, (float)b, (float)c, (float)d, (float)e, (float)f};
    ps_put(s, 3, p, 3);
}
typedef struct { float x0, y0, x1, y1; } PBox;
static inline PBox ps_bounds(const PShape *s) {
    PBox b = {1e9f, 1e9f, -1e9f, -1e9f};
    for (int i = 0; i < s->np; i++) {
        float x = s->xy[i * 2], y = s->xy[i * 2 + 1];
        if (x < b.x0) b.x0 = x;
        if (x > b.x1) b.x1 = x;
        if (y < b.y0) b.y0 = y;
        if (y > b.y1) b.y1 = y;
    }
    return b;
}
// s at k times its size, then moved; hole: drawn the other way round, so it cuts out of what it lies in
static inline void ps_add(PShape *o, const PShape *s, double k, double dx, double dy, int hole) {
    for (int i = 0, p = 0; i < s->n;) {
        int e = i + 1, q = p + 1;
        while (e < s->n && s->op[e] != 1) q += s->op[e] == 3 ? 3 : 1, e++;
        #define PX(j) (s->xy[(j) * 2] * k + dx), (s->xy[(j) * 2 + 1] * k + dy)
        if (!hole) {
            ps_move(o, PX(p));
            for (int j = i + 1, a = p + 1; j < e; j++) if (s->op[j] == 3) ps_curve(o, PX(a), PX(a + 1), PX(a + 2)), a += 3; else ps_line(o, PX(a)), a++;
        } else {
            ps_move(o, PX(q - 1));
            for (int j = e - 1, a = q - 1; j > i; j--) if (s->op[j] == 3) ps_curve(o, PX(a - 1), PX(a - 2), PX(a - 3)), a -= 3; else ps_line(o, PX(a - 1)), a--;
        }
        #undef PX
        i = e, p = q;
    }
    o->bad |= s->bad;
}
static inline void ps_poly(PShape *s, const float *p, int n, int hole) {   // counter-clockwise points
    for (int i = 0; i < n; i++) { const float *q = p + 2 * (hole ? n - 1 - i : i); if (i) ps_line(s, q[0], q[1]); else ps_move(s, q[0], q[1]); }
}
static inline void ps_round(PShape *o, double x0, double y0, double x1, double y1, double rt, double rb, int hole) {   // the radii of the upper and the lower corners
    PShape s = {0};
    double kt = rt * 0.4477, kb = rb * 0.4477;
    ps_move(&s, x0 + rb, y0), ps_line(&s, x1 - rb, y0), ps_curve(&s, x1 - kb, y0, x1, y0 + kb, x1, y0 + rb);
    ps_line(&s, x1, y1 - rt), ps_curve(&s, x1, y1 - kt, x1 - kt, y1, x1 - rt, y1);
    ps_line(&s, x0 + rt, y1), ps_curve(&s, x0 + kt, y1, x0, y1 - kt, x0, y1 - rt);
    ps_line(&s, x0, y0 + rb), ps_curve(&s, x0, y0 + kb, x0 + kb, y0, x0 + rb, y0);
    ps_add(o, &s, 1, 0, 0, hole);
    ps_free(&s);
}

// The picture of s at k pixels a unit, the origin at pixel (ox, oy) with y going up: w x h bytes, row 0 at the top (flip: at the
// bottom). Coverage as a font renderer gives it: exact along a line, 16 lines a pixel.
static inline void ps_raster(const PShape *s, double k, double ox, double oy, int w, int h, int flip, uint8_t *out) {
    typedef struct { float x0, y0, x1, y1; } Edge;
    int ne = 0, cap = 0;
    Edge *e = NULL;
    float cx = 0, cy = 0, sx = 0, sy = 0;
    memset(out, 0, (size_t)w * h);
    #define EDGE(X, Y) do { float x_ = (float)(X), y_ = (float)(Y); \
        if (y_ != cy) { if (ne == cap) { Edge *g = realloc(e, (size_t)(cap = cap ? cap * 2 : 512) * sizeof *e); if (!g) { free(e); return; } e = g; } e[ne++] = (Edge){cx, cy, x_, y_}; } \
        cx = x_, cy = y_; } while (0)
    for (int i = 0, p = 0; i < s->n; i++) {
        const float *q = s->xy + p * 2;
        if (s->op[i] == 1) { if (i) EDGE(sx, sy); cx = sx = (float)(q[0] * k + ox), cy = sy = (float)(q[1] * k + oy), p++; }
        else if (s->op[i] == 2) { EDGE(q[0] * k + ox, q[1] * k + oy); p++; }
        else {
            double x0 = cx, y0 = cy, c[6];
            for (int j = 0; j < 6; j++) c[j] = q[j] * k + (j & 1 ? oy : ox);
            for (int t = 1; t <= 12; t++) {
                double u = t / 12.0, v = 1 - u, a = v * v * v, b = 3 * v * v * u, d = 3 * v * u * u, f = u * u * u;
                EDGE(a * x0 + b * c[0] + d * c[2] + f * c[4], a * y0 + b * c[1] + d * c[3] + f * c[5]);
            }
            p += 3;
        }
    }
    if (s->n) EDGE(sx, sy);
    #undef EDGE
    float *acc = calloc((size_t)w + 2, sizeof *acc), *xs = malloc((size_t)(ne + 1) * sizeof *xs);
    int8_t *ds = malloc((size_t)ne + 1);
    for (int row = 0; acc && xs && ds && row < h; row++) {
        memset(acc, 0, ((size_t)w + 2) * sizeof *acc);
        for (int sub = 0; sub < 16; sub++) {
            float y = (float)row + ((float)sub + 0.5f) / 16;
            int m = 0;
            for (int j = 0; j < ne; j++) {
                float a = e[j].y0, b = e[j].y1;
                if (y < (a < b ? a : b) || y >= (a < b ? b : a)) continue;
                float x = e[j].x0 + (y - a) * (e[j].x1 - e[j].x0) / (b - a);
                int at = m++, d = b > a ? 1 : -1;
                while (at > 0 && xs[at - 1] > x) xs[at] = xs[at - 1], ds[at] = ds[at - 1], at--;
                xs[at] = x, ds[at] = (int8_t)d;
            }
            int wind = 0;
            float from = 0;
            for (int j = 0; j < m; j++) {
                if (!wind) from = xs[j];
                wind += ds[j];
                if (wind) continue;
                float a = from < 0 ? 0 : from, b = xs[j] > (float)w ? (float)w : xs[j];
                if (b <= a) continue;
                int ia = (int)a, ib = (int)b;
                if (ia == ib) acc[ia] += b - a;
                else { acc[ia] += (float)(ia + 1) - a; for (int x = ia + 1; x < ib; x++) acc[x] += 1; if (ib < w) acc[ib] += b - (float)ib; }
            }
        }
        uint8_t *o = out + (size_t)(flip ? row : h - 1 - row) * w;
        for (int x = 0; x < w; x++) { int v = (int)(acc[x] * (255.0f / 16) + 0.5f); o[x] = (uint8_t)(v > 255 ? 255 : v); }
    }
    free(acc), free(xs), free(ds), free(e);
}
