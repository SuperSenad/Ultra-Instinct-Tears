// [UIT 0464, 0465] tests for src/gfx/vkb_mvfit.h: is a game render target a motion buffer, and its encoding.
// cc -O2 -fsanitize=address,undefined -Isrc/gfx tools/tests/test_mvfit.c -lm -o /tmp/t/mvfit && /tmp/t/mvfit
// Synthetic frames: a camera that pans, strafes, walks ahead or stands still over a random depth field gives the
// camera motion at each grid sample; a candidate target is made from it in a given encoding, with moving objects
// (their own motion added) and noise; and targets that are not motion (screen position, normals-like noise).
#include "vkb_mvfit.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static uint64_t rs = 88172645463325252ull;
static double rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (double)(rs >> 11) / 9007199254740992.0; }
enum { SW = 2560, SH = 1440 };

typedef enum { E_PIX, E_UV_NEG_BIAS, E_NDC_SWAP, E_OBJONLY, E_SCREENPOS, E_NOISE, E_HALF } enc;

// frame f's camera motion at sample i (render pixels, previous minus current)
static int g_flat_walk;   // a flat wall straight ahead, walking towards it (or still): motion proportional to screen position
static void cam(int f, int i, double *mx, double *my) {
    double x = ((i % MVF_GX) + 0.5) / MVF_GX * SW, y = ((i / MVF_GX) + 0.5) / MVF_GY * SH;
    double inv_d = g_flat_walk ? 1 : 0.2 + 0.8 * rnd();   // 1 / depth
    int kind = f % 7;
    if (g_flat_walk) kind = kind == 4 || kind == 5 ? 4 : 3;                                 // pan x, pan y, strafe, walk ahead, two still frames, diagonal
    double px = 0, py = 0;
    switch (kind) {
    case 0: px = 6 + f % 5; break;
    case 1: py = -4 - f % 3; break;
    case 2: px = 30 * inv_d; py = 3 * inv_d; break;    // parallax: varies with depth
    case 3: { double s = 0.02 + 0.002 * (f % 4); px = -(x - SW / 2) * s * inv_d; py = -(y - SH / 2) * s * inv_d; } break;
    case 4: case 5: break;
    default: px = 20 * inv_d - 5; py = 12 * inv_d + 2; break;
    }
    *mx = px; *my = py;
}

static void frame(int f, enc e, double objects, double noise, mvf_s *s) {
    for (int i = 0; i < MVF_N; i++) {
        double mx, my;
        cam(f, i, &mx, &my);
        int obj = rnd() < objects;
        double ox = obj ? 8 * (rnd() - 0.5) + 6 : 0, oy = obj ? 8 * (rnd() - 0.5) - 3 : 0;   // its own motion
        double gx = mx + ox + noise * (rnd() - 0.5), gy = my + oy + noise * (rnd() - 0.5);    // what the game would write
        double x = ((i % MVF_GX) + 0.5) / MVF_GX, y = ((i / MVF_GX) + 0.5) / MVF_GY;
        float cx = 0, cy = 0;
        switch (e) {
        case E_PIX: cx = (float)gx; cy = (float)gy; break;
        case E_HALF: cx = (float)(gx / 2); cy = (float)(gy / 2); break;
        case E_UV_NEG_BIAS: cx = (float)(0.5 - gx / SW * 0.5 * 2 / 2 * 2 / 2); cy = (float)(0.5 - gy / SH); cx = (float)(0.5 - gx / SW); break;
        case E_NDC_SWAP: cx = (float)(-2 * gy / SH); cy = (float)(2 * gx / SW); break;
        case E_OBJONLY: if (obj) { cx = (float)(-gx); cy = (float)(-gy); } else { cx = 0; cy = 0; } break;
        case E_SCREENPOS: cx = (float)x; cy = (float)y; break;
        case E_NOISE: cx = (float)rnd(); cy = (float)rnd(); break;
        }
        s[i] = (mvf_s){cx, cy, (float)mx, (float)my};
    }
}

static mvf_cand run(enc e, double objects, double noise, int frames, uint32_t w, uint32_t h) {
    static mvf_s s[MVF_N];
    mvf_cand c; memset(&c, 0, sizeof c);
    c.key = 77 * 2; c.fmt = 0x11; c.w = w; c.h = h;
    for (int f = 0; f < frames && (c.state == 0 || c.state == 1); f++) {
        frame(f, e, objects, noise, s);
        mvf_fit fit; mvf_fit_frame(s, MVF_N, &fit);
        mvf_add(&c, &fit); mvf_judge(&c);
    }
    return c;
}

int main(void) {
    char line[512]; mvf_use u;
    // 1. render pixels, the same sign as ours, 20 % moving objects, a little noise: confirmed, a = 1, b = 0
    mvf_cand c = run(E_PIX, 0.2, 0.05, 400, SW, SH);
    mvf_describe(&c, SW, SH, line, sizeof line); printf("pixels: %s\n", line);
    CHECK(c.state == 1); CHECK(mvf_use_of(&c, &u)); CHECK(fabsf(u.a0 - 1) < 0.02f && fabsf(u.a1 - 1) < 0.02f && fabsf(u.b0) < 0.2f && fabsf(u.b1) < 0.2f && !u.swap && !u.has_clear);
    CHECK(strstr(line, "render pixels, previous minus current") != NULL);
    // 2. UV, the other sign, a 0.5 bias (a unorm target)
    c = run(E_UV_NEG_BIAS, 0.1, 0.0, 400, SW, SH);
    mvf_describe(&c, SW, SH, line, sizeof line); printf("uv: %s\n", line);
    CHECK(c.state == 1); CHECK(mvf_use_of(&c, &u)); CHECK(fabsf(u.a0 * SW + 1) < 0.02f && fabsf(u.b0 - 0.5f) < 1e-3f && fabsf(u.a1 * SH + 1) < 0.02f);
    CHECK(strstr(line, "UV") && strstr(line, "current minus previous"));
    // 3. NDC with the channels swapped (first channel = y, flipped)
    c = run(E_NDC_SWAP, 0.1, 0.0, 400, SW, SH);
    mvf_describe(&c, SW, SH, line, sizeof line); printf("ndc swap: %s\n", line);
    CHECK(c.state == 1); CHECK(mvf_use_of(&c, &u)); CHECK(u.swap);
    // the shader's formula gives back the camera motion: u = (cx - b0) / a0, v = (cy - b1) / a1, motion = swap ? (v, u) : (u, v)
    { double mx = 7, my = -3; float cx = (float)(-2 * my / SH), cy = (float)(2 * mx / SW);
      float uu = (cx - u.b0) / u.a0, vv = (cy - u.b1) / u.a1; CHECK(fabs(vv - mx) < 0.1 && fabs(uu - my) < 0.1); }
    // 4. half resolution in its own pixels
    c = run(E_HALF, 0.1, 0.0, 400, SW / 2, SH / 2);
    mvf_describe(&c, SW, SH, line, sizeof line); printf("half: %s\n", line);
    CHECK(c.state == 1 && strstr(line, "its own (smaller) pixels"));
    // 5. moving things only, cleared to 0 elsewhere (objects' own motion small here: swaying trees and grass)
    c = run(E_OBJONLY, 0.35, 0.0, 600, SW, SH);
    mvf_describe(&c, SW, SH, line, sizeof line); printf("objects only: %s\n", line);
    CHECK(c.state != 1 || (mvf_use_of(&c, &u) && u.has_clear && u.clear_x == 0 && u.clear_y == 0));
    // 6. not motion: screen position (follows the motion while walking ahead, but is not flat when still) and noise
    c = run(E_SCREENPOS, 0, 0, 2000, SW, SH);
    mvf_describe(&c, SW, SH, line, sizeof line); printf("screen position: %s\n", line);
    CHECK(c.state == -1); CHECK(!mvf_use_of(&c, &u));
    g_flat_walk = 1;   // the hard case: every moving frame fits the screen position perfectly at a steady scale
    c = run(E_SCREENPOS, 0, 0, 2000, SW, SH);
    mvf_describe(&c, SW, SH, line, sizeof line); printf("screen position, flat wall: %s\n", line);
    CHECK(c.state == -1);
    c = run(E_PIX, 0, 0, 2000, SW, SH);   // while a real motion buffer still passes there
    CHECK(c.state == 1 || c.state == 0);
    g_flat_walk = 0;
    c = run(E_NOISE, 0, 0, 2000, SW, SH);
    mvf_describe(&c, SW, SH, line, sizeof line); printf("noise: %s\n", line);
    CHECK(c.state == -1);
    // 7. a confirmed buffer that stops matching (reused for something else later): lost
    {
        static mvf_s s[MVF_N]; mvf_cand d = run(E_PIX, 0.1, 0, 400, SW, SH); CHECK(d.state == 1);
        for (int f = 0; f < 400 && d.state == 1; f++) { frame(f, E_NOISE, 0, 0, s); mvf_fit fit; mvf_fit_frame(s, MVF_N, &fit); mvf_add(&d, &fit); mvf_judge(&d); }
        CHECK(d.state == -2); CHECK(!mvf_use_of(&d, &u));
    }
    // 8. a still camera only: never decided either way on the moving test, and NaNs are ignored
    {
        static mvf_s s[MVF_N]; mvf_cand d; memset(&d, 0, sizeof d);
        for (int f = 0; f < 200; f++) {
            for (int i = 0; i < MVF_N; i++) s[i] = (mvf_s){(i % 17) ? 0.f : NAN, 0.f, 0.f, 0.f};
            mvf_fit fit; mvf_fit_frame(s, MVF_N, &fit); mvf_add(&d, &fit); mvf_judge(&d);
        }
        CHECK(d.state == 0 && d.still == 200);
    }
    // 9. table
    { mvf_cand t[MVF_CANDS]; memset(t, 0, sizeof t);
      for (int i = 0; i < MVF_CANDS; i++) CHECK(mvf_find(t, MVF_CANDS, 10 + i, 1) != NULL);
      CHECK(mvf_find(t, MVF_CANDS, 99, 1) == NULL); CHECK(mvf_find(t, MVF_CANDS, 12, 0) == &t[2]); }
    CHECK(mvf_format(0x11) && mvf_format(0x29) && !mvf_format(0x14) && !mvf_format(0x34) && mvf_pairs(0x29) == 2 && mvf_pairs(0x11) == 1);
    if (fails) { printf("test_mvfit: %d FAILED\n", fails); return 1; }
    printf("test_mvfit: all passed\n");
    return 0;
}
