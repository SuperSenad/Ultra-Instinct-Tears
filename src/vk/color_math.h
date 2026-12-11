// [UIT 0488] The colour profiles and the values they stand for (present_color.c; tools/tests/test_color.c).
#pragma once
#include <stdlib.h>
#include <string.h>

enum { UIT_COLOR_BRIGHTNESS, UIT_COLOR_CONTRAST, UIT_COLOR_SATURATION, UIT_COLOR_GAMMA, UIT_COLOR_WARMTH, UIT_COLOR_N };
// what TOTK_COLOR_PRESET may say, in the launcher's order; the last one uses the five custom values
#define UIT_COLOR_PRESETS "default", "vivid", "clarity", "warm", "cool", "custom"
enum { UIT_COLOR_PRESET_N = 6, UIT_COLOR_CUSTOM = 5 };

typedef struct { const char *key; double def, min, max; } uit_color_range;
static const uit_color_range kUitColorRange[UIT_COLOR_N] = {
    {"TOTK_COLOR_BRIGHTNESS", 0, -30, 30}, {"TOTK_COLOR_CONTRAST", 100, 70, 150}, {"TOTK_COLOR_SATURATION", 100, 0, 200},
    {"TOTK_COLOR_GAMMA", 1, 0.8, 1.2}, {"TOTK_COLOR_WARMTH", 0, -50, 50}};
// the profiles' values (brightness %, contrast %, saturation %, gamma, warmth); vivid and clarity as totk-pc-recomp's
static const double kUitColorPreset[UIT_COLOR_PRESET_N - 1][UIT_COLOR_N] = {
    {0, 100, 100, 1, 0}, {0, 115, 135, 0.95, 0}, {2, 110, 115, 1, 0}, {0, 102, 105, 1, 25}, {0, 102, 100, 1, -25}};

static inline int uit_color_preset_parse(const char *v) {
    static const char *const n[UIT_COLOR_PRESET_N] = {UIT_COLOR_PRESETS};
    if (!v || !*v || !strcmp(v, "-")) return 0;
    for (int i = 0; i < UIT_COLOR_PRESET_N; i++) if (!strcmp(v, n[i])) return i;
    return 0;   // unknown: the game's own colours
}
static inline double uit_color_clamp(int which, double v) {
    const uit_color_range *r = &kUitColorRange[which];
    return !(v == v) ? r->def : v < r->min ? r->min : v > r->max ? r->max : v;
}
static inline double uit_color_parse(int which, const char *v) {
    return v && *v && strcmp(v, "-") ? uit_color_clamp(which, atof(v)) : kUitColorRange[which].def;
}
// the shader's constants for a set of values: brightness added, contrast and saturation as factors, gamma, warmth
// (-0.5..0.5); returns 0 when they change nothing (no pass is recorded)
static inline int uit_color_consts(const double v[UIT_COLOR_N], float adj[4], float adj2[4]) {
    adj[0] = (float)(v[UIT_COLOR_BRIGHTNESS] / 100.0), adj[1] = (float)(v[UIT_COLOR_CONTRAST] / 100.0);
    adj[2] = (float)(v[UIT_COLOR_SATURATION] / 100.0), adj[3] = (float)v[UIT_COLOR_GAMMA];
    adj2[0] = (float)(v[UIT_COLOR_WARMTH] / 100.0), adj2[1] = adj2[2] = adj2[3] = 0;
    return adj[0] != 0 || adj[1] != 1 || adj[2] != 1 || adj[3] != 1 || adj2[0] != 0;
}
