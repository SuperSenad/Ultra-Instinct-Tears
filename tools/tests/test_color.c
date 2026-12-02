/* [UIT 0488] Colour profiles (src/vk/color_math.h) and a CPU copy of src/vk/shaders/color_grade.comp's maths.
 *   cc -O1 -Wall -Isrc/vk tools/tests/test_color.c -lm -o /tmp/t/color && /tmp/t/color */
#include <math.h>
#include <stdio.h>
#include "color_math.h"

static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

static float clampf(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static void grade(const float adj[4], const float adj2[4], const float in[3], float out[3]) {   // as the shader
    float c[3];
    for (int i = 0; i < 3; i++) c[i] = (in[i] + adj[0] - 0.5f) * adj[1] + 0.5f;
    c[0] += 0.1f * adj2[0], c[2] -= 0.1f * adj2[0];
    float y = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    for (int i = 0; i < 3; i++) out[i] = powf(clampf(y + (c[i] - y) * adj[2]), adj[3]);
}

int main(void) {
    CHECK(uit_color_preset_parse(NULL) == 0 && uit_color_preset_parse("") == 0 && uit_color_preset_parse("-") == 0);
    CHECK(uit_color_preset_parse("default") == 0 && uit_color_preset_parse("vivid") == 1 && uit_color_preset_parse("custom") == UIT_COLOR_CUSTOM);
    CHECK(uit_color_preset_parse("sepia") == 0);   // unknown: the game's own
    CHECK(uit_color_parse(UIT_COLOR_CONTRAST, NULL) == 100 && uit_color_parse(UIT_COLOR_GAMMA, "-") == 1);
    CHECK(uit_color_parse(UIT_COLOR_BRIGHTNESS, "99") == 30 && uit_color_parse(UIT_COLOR_BRIGHTNESS, "-99") == -30);
    CHECK(uit_color_parse(UIT_COLOR_GAMMA, "0.5") == 0.8 && uit_color_parse(UIT_COLOR_SATURATION, "0") == 0);
    CHECK(uit_color_clamp(UIT_COLOR_WARMTH, NAN) == 0);
    float a[4], b[4];
    double v[UIT_COLOR_N];
    for (int i = 0; i < UIT_COLOR_N; i++) v[i] = kUitColorRange[i].def;
    CHECK(!uit_color_consts(v, a, b));                         // the defaults: no pass
    CHECK(!uit_color_consts(kUitColorPreset[0], a, b));        // the game's own: no pass
    for (int p = 1; p < UIT_COLOR_PRESET_N - 1; p++) {
        CHECK(uit_color_consts(kUitColorPreset[p], a, b));     // every other profile changes something
        for (int i = 0; i < UIT_COLOR_N; i++)                  // and stays inside the sliders' ranges
            CHECK(kUitColorPreset[p][i] >= kUitColorRange[i].min && kUitColorPreset[p][i] <= kUitColorRange[i].max);
    }
    // neutral constants leave every value as it was; black and white stay black and white under gamma
    float n[4] = {0, 1, 1, 1}, n2[4] = {0}, o[3];
    for (float x = 0; x <= 1.0f; x += 0.125f) {
        float in[3] = {x, 1 - x, x * 0.5f};
        grade(n, n2, in, o);
        CHECK(fabsf(o[0] - in[0]) < 1e-6f && fabsf(o[1] - in[1]) < 1e-6f && fabsf(o[2] - in[2]) < 1e-6f);
    }
    float g[4] = {0, 1, 1, 1.2f}, k[3] = {0, 0, 0}, w[3] = {1, 1, 1};
    grade(g, n2, k, o); CHECK(o[0] == 0 && o[1] == 0 && o[2] == 0);
    grade(g, n2, w, o); CHECK(o[0] == 1 && o[1] == 1 && o[2] == 1);
    // saturation 0 is grey; warmth > 0 is redder than blue on a grey input
    float s0[4] = {0, 1, 0, 1}, gr[3] = {0.2f, 0.6f, 0.9f};
    grade(s0, n2, gr, o); CHECK(fabsf(o[0] - o[1]) < 1e-6f && fabsf(o[1] - o[2]) < 1e-6f);
    float wm[4] = {0.25f, 0, 0, 0}, mid[3] = {0.5f, 0.5f, 0.5f};
    grade(n, wm, mid, o); CHECK(o[0] > o[1] && o[1] > o[2]);
    // vivid: more contrast (a dark grey darker, a light grey lighter) and more saturation
    uit_color_consts(kUitColorPreset[1], a, b);
    float dk[3] = {0.3f, 0.3f, 0.3f}, lt[3] = {0.7f, 0.7f, 0.7f}, red[3] = {0.6f, 0.4f, 0.4f};
    grade(a, b, dk, o); CHECK(o[0] < 0.3f);
    grade(a, b, lt, o); CHECK(o[0] > 0.7f);
    grade(a, b, red, o); CHECK(o[0] - o[1] > 0.2f);
    printf(fails ? "%d failed\n" : "ok: colour profiles\n", fails);
    return fails != 0;
}
