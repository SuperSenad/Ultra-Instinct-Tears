/* [UIT 0595] Box test of src/host/prompt_live.c (the keyboard and mouse prompts): the shapes and their pictures, which key
 * is shown, and who is playing. No game data: the glyph search runs on the player's own files (docs/testing-list.md).
 *   cc -O1 -Isrc -Isrc/host tools/tests/test_prompt_live.c src/host/prompts.c src/host/romfix.c src/host/uit_display.c \
 *       -lzstd -lm -lpthread -o /tmp/t/plive && /tmp/t/plive */
#include "../../src/host/prompt_live.c"
const int main_output_res_patch = 1, main_aspect_patch = 1, main_shadow_patch = 1;   /* uit_display.c (romfix.c links it) */
static int fails;
#define CHECK(c) ((c) ? 0 : (printf("FAIL %d: %s\n", __LINE__, #c), fails++))
static double area(const uint8_t *p, int n) { double s = 0; for (int i = 0; i < n; i++) s += p[i] / 255.0; return s; }
static const char *bound(void *c, const char *env) { return !strcmp(env, "TOTK_KEY_A") ? (const char *)c : NULL; }

/* a made-up font texture: the prompt pictures themselves, placed among other things */
static void disc(PShape *s, double cx, double cy, double r, int hole) { ps_round(s, cx - r, cy - r, cx + r, cy + r, r, r, hole); }
static int npaint, lastx, lasty, lastsum;
static void count(void *c, const PromptPaint *p) { (void)c, npaint++, lastx = p->x, lasty = p->y, lastsum = 0; for (int y = 0; y < p->h; y++) for (int x = 0; x < p->w; x++) lastsum += p->px[y * p->pitch + x]; }
int main(void) {
    /* areas: a square with a square hole, exact; a disc */
    uint8_t px[100 * 100];
    PShape s = {0};
    ps_round(&s, 10, 10, 50, 50, 0, 0, 0), ps_round(&s, 20.5, 20, 40, 40, 0, 0, 1);
    ps_raster(&s, 1, 0, 0, 100, 100, 0, px);
    CHECK(fabs(area(px, sizeof px) - (1600 - 19.5 * 20)) < 1);
    CHECK(px[(99 - 30) * 100 + 20] == 128 && px[(99 - 30) * 100 + 15] == 255 && px[(99 - 30) * 100 + 30] == 0);
    ps_free(&s);
    disc(&s, 50, 50, 40, 0), ps_raster(&s, 1, 0, 0, 100, 100, 1, px);
    CHECK(fabs(area(px, sizeof px) - M_PI * 1600) < 20);
    ps_free(&s);

    /* which key: the first one set; of the defaults the mouse button when the mouse plays */
    char t[32];
    for (int k = 0; k < 16; k++) unsetenv(prompt_key_names[k].env);
    unsetenv("TOTK_MOUSE"), unsetenv("TOTK_KEY_PROMPTS");
    key_token(PB_Y, t, sizeof t), CHECK(!strcmp(t, "MouseLeft"));
    key_token(PB_B, t, sizeof t), CHECK(!strcmp(t, "K"));
    setenv("TOTK_MOUSE", "0", 1), key_token(PB_Y, t, sizeof t), CHECK(!strcmp(t, "U"));
    unsetenv("TOTK_MOUSE");
    setenv("TOTK_KEY_A", "E,F", 1), key_token(PB_A, t, sizeof t), CHECK(!strcmp(t, "E"));
    setenv("TOTK_KEY_A", "none", 1), key_token(PB_A, t, sizeof t), CHECK(!t[0]);
    uint32_t g = prompt_live_gen();
    prompt_live_keys(bound, "R"), key_token(PB_A, t, sizeof t), CHECK(!strcmp(t, "R"));   /* changed while playing */
    (void)g;
    const char *sg; char l[32];
    key_label("LShift", &sg, l, sizeof l), CHECK(sg && !strcmp(sg, "shift"));
    key_label("e", &sg, l, sizeof l), CHECK(!sg && !strcmp(l, "E"));
    key_label("RCtrl", &sg, l, sizeof l), CHECK(!sg && !strcmp(l, "Ctrl"));
    key_label("Slash", &sg, l, sizeof l), CHECK(!sg && !strcmp(l, "/"));

    /* who plays */
    prompt_live_reset();
    CHECK(prompt_live_on() && !prompt_live_keyboard());
    g = prompt_live_gen();
    prompt_live_device(0), CHECK(prompt_live_gen() == g);
    prompt_live_device(1), CHECK(prompt_live_keyboard() && prompt_live_gen() == g + 1);
    prompt_live_device(1), CHECK(prompt_live_gen() == g + 1);
    prompt_live_device(0), CHECK(!prompt_live_keyboard() && prompt_live_gen() == g + 2);
    prompt_live_reset(), setenv("TOTK_KEY_PROMPTS", "always", 1);
    CHECK(prompt_live_keyboard()), prompt_live_device(0), CHECK(prompt_live_keyboard());
    prompt_live_reset(), setenv("TOTK_KEY_PROMPTS", "off", 1);
    CHECK(!prompt_live_on() && !prompt_live_letter(0)), prompt_live_device(1), CHECK(!prompt_live_keyboard());
    prompt_live_reset(), unsetenv("TOTK_KEY_PROMPTS");
    CHECK(prompt_live_letter(0) == 0x25CB && prompt_live_letter(3) == 0x25A1);

    /* found where it was written, dropped when something else is written there, the way back is the game's own picture */
    PShape base = {0};
    disc(&base, 320, 302.5, 282, 0), disc(&base, 320, 302.5, 140, 1), disc(&base, 320, 302.5, 60, 0);
    Face none = {NULL, 0, 700};
    CHECK(tmpl_add(&none, PB_A, &base, NULL, .075, 0) == 1);
    static uint8_t tex[256 * 256];
    for (int i = 0; i < 256 * 256; i++) tex[i] = (uint8_t)(i % 256 > 200 ? i * 7 : 0);
    ps_raster(&base, .075, 0.3, 0.2, 48, 46, 1, px);   /* a part of a pixel off, as the game's font renderer may be */
    for (int y = 0; y < 46; y++) memcpy(tex + (100 + y) * 256 + 60, px + y * 48, 48);
    prompt_live_atlas(7, 256, 256, 0, 256, tex);
    npaint = 0, prompt_live_atlas_paint(7, 0, count, NULL), CHECK(npaint == 0);        /* the controller: nothing to draw */
    prompt_live_atlas_paint(7, 1, count, NULL), CHECK(npaint == 1 && abs(lastx - 62) <= 1 && abs(lasty - 101) <= 1);
    npaint = 0, prompt_live_device(1), prompt_live_atlas_paint(7, 0, count, NULL), CHECK(npaint == 1);
    /* [UIT 0596] another large texture: the first keeps its prompt, and nothing is drawn over the other */
    static uint8_t other[256 * 256];
    for (int k = 20; k < 30; k++) {
        memset(other, k, sizeof other), prompt_live_atlas((uint64_t)k, 256, 256, 0, 256, other);
        npaint = 0, prompt_live_atlas_paint((uint64_t)k, 1, count, NULL), CHECK(npaint == 0);
    }
    npaint = 0, prompt_live_atlas_paint(7, 1, count, NULL), CHECK(npaint == 1);
    prompt_live_atlas(7, 256, 256, 200, 210, tex + 200 * 256), npaint = 0, prompt_live_atlas_paint(7, 1, count, NULL), CHECK(npaint == 1);
    atlas_forget(g_at[0].nf ? g_at[0].f[0].t : g_at[1].nf ? g_at[1].f[0].t : g_at[2].f[0].t);
    npaint = 0, prompt_live_atlas_paint(7, 1, count, NULL), CHECK(npaint == 0);
    memset(tex + 100 * 256, 0, 40 * 256), prompt_live_atlas(7, 256, 256, 100, 140, tex + 100 * 256);
    memset(tex + 110 * 256, 0, 20 * 256), prompt_live_atlas(7, 256, 256, 104, 136, tex + 104 * 256);
    npaint = 0, prompt_live_atlas_paint(7, 1, count, NULL), CHECK(npaint == 0);
    ps_free(&base), prompt_live_reset();
    printf(fails ? "prompt live: %d failed\n" : "prompt live: all ok\n", fails);
    return fails != 0;
}
