// [UIT 0492] HDR10 output's numbers (TOTK_HDR; src/vk/present_hdr.c, src/gfx/vkb_hdr.c): the settings, PQ (SMPTE ST
// 2084), the Rec. 709 -> Rec. 2020 matrix (ITU-R BT.2087), the colour profile in linear light, and the way back from a
// 10-bit PQ swapchain to an sRGB byte for screenshots. Pure C, shared with tools/tests/test_hdr.c; the shaders
// (src/vk/shaders/hdr_*.comp / .frag) do the same sums.
// Adapted in part from totk-pc-recomp (runtime/vk_hdr.c, MIT; Copyright (c) 2026 Valiantsin Dzerakh).
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// ---- settings: TOTK_HDR_PEAK_NITS, TOTK_HDR_GAME_NITS (paper white), TOTK_HDR_UI_NITS, TOTK_HDR_HUE (percent)
enum { UIT_HDR_PEAK, UIT_HDR_GAME, UIT_HDR_UI, UIT_HDR_HUE, UIT_HDR_N };
typedef struct { const char *key; double def, min, max; } uit_hdr_range;
static const uit_hdr_range kUitHdrRange[UIT_HDR_N] = {
    {"TOTK_HDR_PEAK_NITS", 1000, 400, 10000}, {"TOTK_HDR_GAME_NITS", 203, 80, 500},
    {"TOTK_HDR_UI_NITS", 203, 80, 500}, {"TOTK_HDR_HUE", 70, 0, 100}};

static inline double uit_hdr_clamp(int which, double v) {
    const uit_hdr_range *r = &kUitHdrRange[which];
    return !(v == v) ? r->def : v < r->min ? r->min : v > r->max ? r->max : v;
}
static inline double uit_hdr_parse(int which, const char *v) {
    return v && *v && strcmp(v, "-") ? uit_hdr_clamp(which, atof(v)) : kUitHdrRange[which].def;
}
// The tonemap's constants (support buffer byte UIT_HDR_SUPPORT_OFF, read by shaders/hdr_tonemap.frag): the picture's
// white against the HUD's, the peak against the picture's white, the hue correction 0..1.
enum { UIT_HDR_SUPPORT_OFF = 1472, UIT_HDR_SUPPORT_END = 1488 };
static inline void uit_hdr_support(const double v[UIT_HDR_N], float out[4]) {
    out[0] = (float)(v[UIT_HDR_GAME] / v[UIT_HDR_UI]);
    out[1] = v[UIT_HDR_PEAK] > v[UIT_HDR_GAME] ? (float)(v[UIT_HDR_PEAK] / v[UIT_HDR_GAME]) : 1.0f;
    out[2] = (float)(v[UIT_HDR_HUE] / 100.0);
    out[3] = 0;
}

// ---- transfer functions
static const double kPqM1 = 0.1593017578125, kPqM2 = 78.84375, kPqC1 = 0.8359375, kPqC2 = 18.8515625, kPqC3 = 18.6875;
static inline double uit_pq_encode(double nits) {   // nits -> PQ signal 0..1
    double y = nits <= 0 ? 0 : nits >= 10000 ? 1 : nits / 10000.0;
    double p = pow(y, kPqM1);
    return pow((kPqC1 + kPqC2 * p) / (1.0 + kPqC3 * p), kPqM2);
}
static inline double uit_pq_decode(double e) {      // PQ signal 0..1 -> nits
    if (e <= 0) return 0;
    double p = pow(e > 1 ? 1 : e, 1.0 / kPqM2), n = p - kPqC1;
    return 10000.0 * pow((n > 0 ? n : 0) / (kPqC2 - kPqC3 * p), 1.0 / kPqM1);
}
static inline double uit_srgb_decode(double c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
static inline double uit_srgb_encode(double l) { return l <= 0.0031308 ? 12.92 * l : 1.055 * pow(l, 1.0 / 2.4) - 0.055; }

// Rec. 709 -> Rec. 2020 (BT.2087), rows; and its inverse
static const double kUit709to2020[9] = {0.6274, 0.3293, 0.0433, 0.0691, 0.9195, 0.0114, 0.0164, 0.0880, 0.8956};
static const double kUit2020to709[9] = {1.6605, -0.5876, -0.0728, -0.1246, 1.1329, -0.0083, -0.0182, -0.1006, 1.1187};
static inline void uit_mat3(const double m[9], const double in[3], double out[3]) {
    double r[3];
    for (int k = 0; k < 3; k++) r[k] = m[3 * k] * in[0] + m[3 * k + 1] * in[1] + m[3 * k + 2] * in[2];
    memcpy(out, r, sizeof r);
}

// ---- the colour profile in linear light (relative to the white at 1.0), the HDR counterpart of color_grade.comp's
// encoded-value sums, matched at mid-grey: brightness b as an exposure (1 + 2b)^2.2 (0.5 encoded -> 0.5 + b), contrast
// as a power around linear mid-grey 0.18, warmth as the same red/blue push at mid-grey, saturation against Rec. 709
// luma, gamma as a power with the white kept at 1. adj / adj2 as uit_color_consts makes them.
static inline void uit_hdr_grade(double c[3], const float adj[4], const float adj2[4]) {
    double b = adj[0], con = adj[1], sat = adj[2], g = adj[3], w = adj2[0];
    double k = pow(1.0 + 2.0 * b, 2.2);
    double wr = pow(1.0 + 0.2 * w, 2.2), wb = pow(1.0 - 0.2 * w, 2.2);
    for (int i = 0; i < 3; i++) {
        double x = c[i] > 0 ? c[i] * k : 0;
        x = x > 0 ? 0.18 * pow(x / 0.18, con) : 0;
        c[i] = x;
    }
    c[0] *= wr, c[2] *= wb;
    double y = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
    for (int i = 0; i < 3; i++) {
        double x = y + (c[i] - y) * sat;
        c[i] = x > 0 ? pow(x, g) : 0;
    }
}

// ---- one pixel as the encode pass does it (shaders/hdr_encode.comp): in, linear Rec. 709 with the HUD's white at 1.0
// (srgb: an sRGB-encoded 8-bit value, decoded first); out, the PQ signal of Rec. 2020 at ui nits for 1.0, capped at
// the peak. grade: adj / adj2 or NULL.
static inline void uit_hdr_encode_px(const double in[3], int srgb, double ui_nits, double peak, const float *adj,
                                     const float *adj2, double out[3]) {
    double c[3];
    for (int k = 0; k < 3; k++) {
        double v = in[k] > 0 ? in[k] : 0;
        c[k] = srgb ? uit_srgb_decode(v > 1 ? 1 : v) : v;
    }
    if (adj) uit_hdr_grade(c, adj, adj2);
    uit_mat3(kUit709to2020, c, c);
    for (int k = 0; k < 3; k++) {
        double n = (c[k] > 0 ? c[k] : 0) * ui_nits;
        out[k] = uit_pq_encode(n < peak ? n : peak);
    }
}

// ---- the way back (F12 screenshots of an HDR10 swapchain): a 10-bit PQ pixel (A2B10G10R10: R in the low bits;
// a2r: A2R10G10B10, B low) to sRGB bytes, the HUD's white as 255 and brighter clipped.
static inline void uit_hdr_px_to_srgb8(uint32_t v, int a2r, double ui_nits, uint8_t out[3]) {
    double c[3] = {(double)(v & 1023), (double)(v >> 10 & 1023), (double)(v >> 20 & 1023)};
    if (a2r) { double t = c[0]; c[0] = c[2]; c[2] = t; }
    for (int k = 0; k < 3; k++) c[k] = uit_pq_decode(c[k] / 1023.0) / ui_nits;
    uit_mat3(kUit2020to709, c, c);
    for (int k = 0; k < 3; k++) {
        double l = c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k];
        out[k] = (uint8_t)(uit_srgb_encode(l) * 255.0 + 0.5);
    }
}
static inline void uit_hdr_to_srgb8(const uint8_t *in, uint8_t *out, size_t px, int a2r, double ui_nits) {
    for (size_t i = 0; i < px; i++) {
        uint32_t v;
        memcpy(&v, in + 4 * i, 4);
        uit_hdr_px_to_srgb8(v, a2r, ui_nits, out + 4 * i);
        out[4 * i + 3] = 255;
    }
}
