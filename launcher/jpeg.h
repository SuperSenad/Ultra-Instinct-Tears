// [UIT 0586] A small reader of baseline JPEG pictures (ISO 10918-1), for the photo the game keeps with every save (caption.sav).
// 8 bits, one or three components, any sampling up to 2 x 2, no progressive ones. Every read is checked: a damaged file is no picture.
#pragma once
#include <SDL3/SDL.h>
#include <stdint.h>
#include <string.h>

namespace ut {

struct JpegReader {
    struct Huff { uint8_t sym[256]; int maxcode[18], first[17], at[17]; bool ok; };   // codes by length
    const uint8_t *p, *e;
    uint32_t bits = 0;
    int nb = 0;
    bool bad = false, ended = false;
    Huff dc[4], ac[4];
    uint16_t q[4][64] = {};

    int bit() {
        if (!nb) {
            uint32_t b = 0;                       // past the end: zeros, as every reader does
            if (!ended && p < e) {
                b = *p++;
                if (b == 0xff) {
                    if (p < e && *p == 0) p++;
                    else p--, ended = true, b = 0;   // a marker: the data ends here
                }
            } else if (++over > 4096) bad = true;
            bits = b, nb = 8;
        }
        return bits >> --nb & 1;
    }
    int over = 0;
    int get(int n) { int v = 0; while (n-- > 0) v = v << 1 | bit(); return v; }
    static int extend(int v, int n) { return n && v < 1 << (n - 1) ? v - (1 << n) + 1 : v; }
    int symbol(const Huff &h) {
        int c = 0;
        for (int l = 1; l <= 16; l++) {
            c = c << 1 | bit();
            if (h.maxcode[l] >= 0 && c <= h.maxcode[l]) return h.sym[(h.at[l] + c - h.first[l]) & 255];
        }
        bad = true;
        return 0;
    }
    static void idct(const int *in, uint8_t *out, int stride) {
        // the sum of the standard, in two passes; c[u][x] = C(u) / 2 * cos((2x + 1) u pi / 16)
        static float c[8][8];
        static bool ready = false;
        if (!ready) {
            for (int u = 0; u < 8; u++) for (int x = 0; x < 8; x++) c[u][x] = (u ? 0.5f : 0.35355339f) * SDL_cosf((2 * x + 1) * u * 3.14159265f / 16);
            ready = true;
        }
        float t[64];
        for (int v = 0; v < 8; v++) for (int x = 0; x < 8; x++) { float s = 0; for (int u = 0; u < 8; u++) s += c[u][x] * in[v * 8 + u]; t[v * 8 + x] = s; }
        for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) {
            float s = 128.5f;
            for (int v = 0; v < 8; v++) s += c[v][y] * t[v * 8 + x];
            out[y * stride + x] = s <= 0 ? 0 : s >= 255 ? 255 : (uint8_t)s;
        }
    }

    // RGBA8 rows, SDL_malloc'ed; null: not a picture this reads
    uint8_t *read(const uint8_t *b, size_t n, int *pw, int *ph) {
        static const uint8_t zig[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
                                        35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
        struct Comp { int id = 0, h = 0, v = 0, tq = 0, td = 0, ta = 0, pred = 0, stride = 0, rows = 0; uint8_t *px = nullptr; } c[3];
        int w = 0, h = 0, nc = 0, restart = 0, hm = 1, vm = 1;
        uint8_t *out = nullptr;
        e = b + n;
        if (n < 4 || b[0] != 0xff || b[1] != 0xd8) return nullptr;
        for (const uint8_t *m = b + 2; e - m >= 4;) {
            if (m[0] != 0xff) return nullptr;
            int t = m[1];
            if (t == 0xff) { m++; continue; }
            size_t l = (size_t)m[2] << 8 | m[3];
            const uint8_t *s = m + 4, *z = m + 2 + l;
            if (l < 2 || l > (size_t)(e - m - 2)) return nullptr;
            if (t == 0xdb) {
                while (s < z) {
                    int k = *s++, wide = k >> 4;
                    if ((k & 15) > 3 || wide > 1 || z - s < 64 * (wide + 1)) return nullptr;
                    for (int i = 0; i < 64; i++) { q[k & 15][zig[i]] = wide ? (uint16_t)(s[0] << 8 | s[1]) : s[0]; s += wide + 1; }
                }
            } else if (t == 0xc4) {
                while (z - s >= 17) {
                    int k = *s++, total = 0, code = 0;
                    if ((k & 15) > 3 || k >> 4 > 1) return nullptr;
                    Huff &g = k >> 4 ? ac[k & 15] : dc[k & 15];
                    for (int i = 1; i <= 16; i++) {
                        g.first[i] = code, g.at[i] = total, g.maxcode[i] = s[i - 1] ? code + s[i - 1] - 1 : -1;
                        code = (code + s[i - 1]) << 1, total += s[i - 1];
                    }
                    s += 16;
                    if (total > 256 || z - s < total) return nullptr;
                    memcpy(g.sym, s, (size_t)total), s += total, g.ok = true;
                }
            } else if (t == 0xdd) {
                if (z - s < 2) return nullptr;
                restart = s[0] << 8 | s[1];
            } else if (t == 0xc0 || t == 0xc1) {
                if (z - s < 6 || s[0] != 8 || nc) return nullptr;
                h = s[1] << 8 | s[2], w = s[3] << 8 | s[4], nc = s[5];
                if (!w || !h || w > 4096 || h > 4096 || (nc != 1 && nc != 3) || z - s < 6 + nc * 3) return nullptr;
                for (int i = 0; i < nc; i++) {
                    Comp &k = c[i];
                    k.id = s[6 + i * 3], k.h = s[7 + i * 3] >> 4, k.v = s[7 + i * 3] & 15, k.tq = s[8 + i * 3];
                    if (k.h < 1 || k.h > 2 || k.v < 1 || k.v > 2 || k.tq > 3) return nullptr;
                    if (nc == 1) k.h = k.v = 1;
                    hm = SDL_max(hm, k.h), vm = SDL_max(vm, k.v);
                }
            } else if (t >= 0xc2 && t <= 0xcf && t != 0xc8 && t != 0xcc) return nullptr;   // progressive and others
            else if (t == 0xda) {
                if (!nc || z - s < 1 + nc * 2 || s[0] != nc) return nullptr;
                for (int i = 0; i < nc; i++)
                    for (Comp &k : c) if (k.h && k.id == s[1 + i * 2]) k.td = s[2 + i * 2] >> 4 & 3, k.ta = s[2 + i * 2] & 3;
                p = z;
                int mw = (w + hm * 8 - 1) / (hm * 8), mh = (h + vm * 8 - 1) / (vm * 8), left = restart;
                bool ok = true;
                for (int i = 0; i < nc; i++) {
                    c[i].stride = mw * c[i].h * 8, c[i].rows = mh * c[i].v * 8;
                    c[i].px = (uint8_t *)SDL_calloc((size_t)c[i].stride, (size_t)c[i].rows);
                    ok = ok && c[i].px && dc[c[i].td].ok && ac[c[i].ta].ok;
                }
                for (int y = 0; y < mh && ok && !bad; y++) for (int x = 0; x < mw && !bad; x++) {
                    if (restart && !left) {       // a fresh start: the marker RSTn, and the sums from zero
                        nb = 0, ended = false, left = restart;
                        while (e - p >= 2 && !(p[0] == 0xff && p[1] >= 0xd0 && p[1] <= 0xd7)) p++;
                        if (e - p >= 2) p += 2;
                        for (Comp &k : c) k.pred = 0;
                    }
                    left--;
                    for (int i = 0; i < nc; i++) for (int v = 0; v < c[i].v; v++) for (int u = 0; u < c[i].h; u++) {
                        int k[64] = {};
                        const uint16_t *tq = q[c[i].tq];
                        int s0 = symbol(dc[c[i].td]) & 15;
                        c[i].pred += extend(get(s0), s0);
                        k[0] = c[i].pred * tq[0];
                        for (int j = 1; j < 64 && !bad; j++) {
                            int rs = symbol(ac[c[i].ta]), sz = rs & 15;
                            if (!sz) { if (rs >> 4 != 15) break; j += 15; continue; }
                            j += rs >> 4;
                            if (j > 63) { bad = true; break; }
                            k[zig[j]] = extend(get(sz), sz) * tq[zig[j]];
                        }
                        idct(k, c[i].px + (size_t)((y * c[i].v + v) * 8) * c[i].stride + (x * c[i].h + u) * 8, c[i].stride);
                    }
                }
                if (ok && !bad) out = (uint8_t *)SDL_malloc((size_t)w * h * 4);
                if (out)
                    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                        uint8_t *o = out + ((size_t)y * w + x) * 4;
                        float v[3] = {0, 128, 128};
                        for (int i = 0; i < nc; i++) {   // the smaller planes between their points, so colors have no steps
                            const Comp &k = c[i];
                            float fx = (x + 0.5f) * k.h / hm - 0.5f, fy = (y + 0.5f) * k.v / vm - 0.5f;
                            int cw = (w * k.h + hm - 1) / hm, ch = (h * k.v + vm - 1) / vm;
                            int x0 = SDL_clamp((int)SDL_floorf(fx), 0, cw - 1), y0 = SDL_clamp((int)SDL_floorf(fy), 0, ch - 1), x1 = SDL_min(x0 + 1, cw - 1), y1 = SDL_min(y0 + 1, ch - 1);
                            float ax = SDL_clamp(fx - x0, 0.0f, 1.0f), ay = SDL_clamp(fy - y0, 0.0f, 1.0f);
                            const uint8_t *a = k.px + (size_t)y0 * k.stride, *d = k.px + (size_t)y1 * k.stride;
                            v[i] = (a[x0] * (1 - ax) + a[x1] * ax) * (1 - ay) + (d[x0] * (1 - ax) + d[x1] * ax) * ay;
                        }
                        float cb = v[1] - 128, cr = v[2] - 128, rgb[3] = {v[0] + 1.402f * cr, v[0] - 0.344136f * cb - 0.714136f * cr, v[0] + 1.772f * cb};
                        for (int i = 0; i < 3; i++) o[i] = (uint8_t)SDL_clamp(rgb[i] + 0.5f, 0.0f, 255.0f);
                        o[3] = 255;
                    }
                for (Comp &k : c) SDL_free(k.px);
                *pw = w, *ph = h;
                return out;
            } else if (t == 0xd9) return nullptr;
            m = z;
        }
        return nullptr;
    }
};
inline uint8_t *jpeg_rgba(const uint8_t *b, size_t n, int *w, int *h) {
    JpegReader *r = (JpegReader *)SDL_calloc(1, sizeof(JpegReader));   // (its tables are large for a stack)
    uint8_t *o = r ? r->read(b, n, w, h) : nullptr;
    SDL_free(r);
    return o;
}

}  // namespace ut
