/* [UIT 0595] Keyboard and mouse prompts, live: see prompt_live.h. */
#include "prompt_live.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uit_str.h"
#include "../runtime/logline.h"
#define LOG(...) uit_logline("[totk] key prompts: " __VA_ARGS__)

/* ======================================== the setting and the device ======================================== */
static _Atomic int g_mode = -1;   /* 0 off, 1 auto, 2 always */
static _Atomic int g_kb;
static _Atomic uint32_t g_gen = 1;
static int mode(void) {
    int m = atomic_load_explicit(&g_mode, memory_order_relaxed);
    if (m >= 0) return m;
    const char *v = getenv("TOTK_KEY_PROMPTS");
    m = !v || !*v || !strcmp(v, "-") || !uit_stricmp(v, "auto") ? 1 : !uit_stricmp(v, "always") ? 2 : 0;
    if (m == 2) atomic_store(&g_kb, 1);
    atomic_store(&g_mode, m);
    return m;
}
int prompt_live_on(void) { return mode() > 0; }
int prompt_live_keyboard(void) { return mode() > 0 && atomic_load_explicit(&g_kb, memory_order_relaxed); }
uint32_t prompt_live_gen(void) { return atomic_load_explicit(&g_gen, memory_order_relaxed); }
void prompt_live_device(int kb) {
    if (mode() != 1 || atomic_load_explicit(&g_kb, memory_order_relaxed) == !!kb) return;
    atomic_store(&g_kb, !!kb);
    atomic_fetch_add(&g_gen, 1);
}

/* ======================================== the prompts ======================================== */
/* the button font's glyphs: PB_* first (prompts.h), then the sticks */
enum { D_UP = 1, D_DOWN = 2, D_LEFT = 4, D_RIGHT = 8, D_ALL = 15, D_PRESS = 16, D_WIDE = 32 };
static const struct { uint32_t cp; char stick; uint8_t dir; } kStick[] = {
    {0xE050, 'L', D_DOWN}, {0xE051, 'R', D_DOWN}, {0xE052, 'L', D_UP}, {0xE053, 'R', D_UP}, {0xE054, 'L', D_LEFT | D_RIGHT}, {0xE055, 'R', D_LEFT | D_RIGHT},
    {0xE056, 'L', D_PRESS}, {0xE057, 'R', D_PRESS}, {0xE058, 'L', D_RIGHT}, {0xE059, 'R', D_RIGHT}, {0xE05A, 'L', D_LEFT}, {0xE05B, 'R', D_LEFT},
    {0xE05C, 'L', D_UP | D_DOWN}, {0xE05D, 'R', D_UP | D_DOWN}, {0xE05E, 'L', D_ALL}, {0xE05F, 'R', D_ALL}, {0xE068, 'R', D_ALL}};
enum { NSTICK = sizeof kStick / sizeof *kStick, ID_STICK = PB_COUNT, ID_LETTER = ID_STICK + NSTICK, NID = ID_LETTER + 4 };
static const uint32_t kCp[PB_COUNT] = {0xE040, 0xE041, 0xE042, 0xE043, 0xE044, 0xE045, 0xE046, 0xE047, 0xE04B, 0xE04C,
                                       0xE049, 0xE060, 0xE061, 0xE062, 0xE063, 0xE064, 0xE065};
/* circle, disc, triangle, square: in the game's text font, and in none of its texts in any language */
static const uint16_t kStandIn[4] = {0x25CB, 0x25CF, 0x25B3, 0x25A1};
uint16_t prompt_live_letter(int b) { return b >= 0 && b < 4 && prompt_live_on() ? kStandIn[b] : 0; }

/* the keys (input_map.h kUitButtons: names and defaults; tools/tests/test_prompts.c checks they agree) */
const struct PromptKeyName prompt_key_names[16] = {
    {"TOTK_KEY_A", "J"}, {"TOTK_KEY_B", "K,Space"}, {"TOTK_KEY_X", "I"}, {"TOTK_KEY_Y", "U,MouseLeft"}, {"TOTK_KEY_L", "Q"}, {"TOTK_KEY_R", "E"},
    {"TOTK_KEY_ZL", "LAlt"}, {"TOTK_KEY_ZR", "LShift,MouseRight"}, {"TOTK_KEY_PLUS", "Enter"}, {"TOTK_KEY_MINUS", "Tab,Esc"},
    {"TOTK_KEY_DUP", "T"}, {"TOTK_KEY_DDOWN", "G"}, {"TOTK_KEY_DLEFT", "F"}, {"TOTK_KEY_DRIGHT", "H"}, {"TOTK_KEY_LSTICK", "Z"}, {"TOTK_KEY_RSTICK", "C"}};
enum { K_DUP = 10, K_DDOWN, K_DLEFT, K_DRIGHT, K_LSTICK, K_RSTICK };
static char g_keys[16][96];    /* as they are now (prompt_live_keys); empty: from the settings */
static int g_mouse = -1;
static int mouse_camera(void) { const char *v = getenv("TOTK_MOUSE"); return g_mouse >= 0 ? g_mouse : !(v && (!strcmp(v, "0") || !uit_stricmp(v, "off"))); }
/* the key shown for a button: the first one set; of the defaults the mouse button, when the mouse plays */
static void key_token(int k, char *tok, size_t cap) {
    const char *v = g_keys[k][0] ? g_keys[k] : getenv(prompt_key_names[k].env);
    int def = !v || !*v || !strcmp(v, prompt_key_names[k].def);
    if (def) v = prompt_key_names[k].def;
    if (def && mouse_camera() && strstr(v, "Mouse")) v = strstr(v, "Mouse");
    size_t n = 0;
    while (*v == ' ' || *v == ',') v++;
    while (*v && *v != ',' && *v != ' ' && n + 1 < cap) tok[n++] = *v++;
    tok[n] = 0;
    if (!uit_stricmp(tok, "none")) tok[0] = 0;   /* no key: the controller's button stays */
}

/* ======================================== drawing ======================================== */
#define CY 302.5   /* the middle of the game's round buttons; they are 565 high */
#define FULL 565.0
typedef struct { const uint8_t *otf; size_t n; double cap; } Face;   /* the text font; cap: the height of its capitals */
static int face_open(Face *f, const uint8_t *otf, size_t n) {
    PShape s;
    if (!prompts_outline(otf, n, 'H', &s, NULL)) return 0;
    PBox b = ps_bounds(&s);
    ps_free(&s);
    *f = (Face){otf, n, b.y1 - b.y0};
    return f->cap > 100;
}
/* a word on one line at k font units, its ink centred on (cx, cy); capitals and digits stand on one line */
static int word(const Face *f, PShape *o, const char *t, double cx, double cy, double cap, double maxw, int hole) {
    PShape all = {0};
    double x = 0;
    int plain = 1;
    for (const char *c = t; *c; c++) {
        PShape g;
        int adv = 0;
        if (!prompts_outline(f->otf, f->n, (uint8_t)*c, &g, &adv)) { ps_free(&all); return 0; }
        ps_add(&all, &g, 1, x, 0, 0);
        ps_free(&g);
        x += adv;
        plain &= (*c >= '0' && *c <= '9') || (*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z');
    }
    PBox b = ps_bounds(&all);
    double k = cap / f->cap, h = b.y1 - b.y0;
    if (!plain) k = cap * 1.25 / f->cap;                  /* a sign: a little larger, in the middle */
    if (!plain && h * k > cap) k = cap / h;
    if ((b.x1 - b.x0) * k > maxw) k = maxw / (b.x1 - b.x0);
    ps_add(o, &all, k, cx - (b.x0 + b.x1) / 2 * k, cy - (plain ? f->cap / 2 : (b.y0 + b.y1) / 2) * k, hole);
    ps_free(&all);
    return 1;
}
/* signs, in a square of side 2 around (0, 0) */
static void sign(PShape *o, const char *what, double cx, double cy, double r, int hole) {
    PShape s = {0};
    #define P(...) do { const float p_[] = {__VA_ARGS__}; ps_poly(&s, p_, (int)(sizeof p_ / sizeof *p_ / 2), 0); } while (0)
    if (!strcmp(what, "shift")) P(-.36f, -.92f, .36f, -.92f, .36f, 0, .92f, 0, 0, .95f, -.92f, 0, -.36f, 0);
    else if (!strcmp(what, "caps")) { P(-.32f, -.42f, .32f, -.42f, .32f, .14f, .86f, .14f, 0, .98f, -.86f, .14f, -.32f, .14f); P(-.32f, -.95f, .32f, -.95f, .32f, -.65f, -.32f, -.65f); }
    else if (!strcmp(what, "space")) P(-1, -.42f, 1, -.42f, 1, .36f, .72f, .36f, .72f, -.12f, -.72f, -.12f, -.72f, .36f, -1, .36f);
    else if (!strcmp(what, "enter")) P(-.98f, -.22f, -.38f, -.82f, -.38f, -.37f, .92f, -.37f, .92f, .78f, .60f, .78f, .60f, -.07f, -.38f, -.07f, -.38f, .38f);
    else if (!strcmp(what, "back")) P(-1, 0, -.30f, -.70f, -.30f, -.17f, 1, -.17f, 1, .17f, -.30f, .17f, -.30f, .70f);
    else if (!strcmp(what, "tab")) { P(-.98f, -.15f, .02f, -.15f, .02f, -.62f, .62f, 0, .02f, .62f, .02f, .15f, -.98f, .15f); P(.68f, -.62f, .98f, -.62f, .98f, .62f, .68f, .62f); }
    else if (!strcmp(what, "up")) P(-.85f, -.55f, .85f, -.55f, 0, .72f);
    else if (!strcmp(what, "down")) P(.85f, .55f, -.85f, .55f, 0, -.72f);
    else if (!strcmp(what, "left")) P(.55f, -.85f, .55f, .85f, -.72f, 0);
    else if (!strcmp(what, "right")) P(-.55f, .85f, -.55f, -.85f, .72f, 0);
    #undef P
    ps_add(o, &s, r, cx, cy, hole);
    ps_free(&s);
}
static int uit_strnicmp5(const char *a, const char *b) { char x[6] = ""; for (int i = 0; i < 5 && a[i]; i++) x[i] = a[i]; return uit_stricmp(x, b); }
/* what is on a key: a sign, or a word (one letter for most) */
static void key_label(const char *tok, const char **sg, char *text, size_t cap) {
    static const struct { const char *tok, *sign, *text; } t[] = {
        {"LShift", "shift", 0}, {"RShift", "shift", 0}, {"CapsLock", "caps", 0}, {"Space", "space", 0}, {"Enter", "enter", 0}, {"Backspace", "back", 0},
        {"Tab", "tab", 0}, {"Up", "up", 0}, {"Down", "down", 0}, {"Left", "left", 0}, {"Right", "right", 0}, {"Esc", 0, "Esc"}, {"LAlt", 0, "Alt"}, {"RAlt", 0, "Alt"},
        {"LCtrl", 0, "Ctrl"}, {"RCtrl", 0, "Ctrl"}, {"Minus", 0, "-"}, {"Equals", 0, "="}, {"LeftBracket", 0, "["}, {"RightBracket", 0, "]"}, {"Backslash", 0, "\\"},
        {"Semicolon", 0, ";"}, {"Apostrophe", 0, "'"}, {"Grave", 0, "`"}, {"Comma", 0, ","}, {"Period", 0, "."}, {"Slash", 0, "/"}};
    *sg = NULL;
    for (size_t i = 0; i < sizeof t / sizeof *t; i++)
        if (!uit_stricmp(tok, t[i].tok)) { *sg = t[i].sign; snprintf(text, cap, "%s", t[i].text ? t[i].text : ""); return; }
    snprintf(text, cap, "%s", tok);
    if (text[0] >= 'a' && text[0] <= 'z') text[0] = (char)(text[0] - 32);
}
static double sign_size(const char *s) { return !strcmp(s, "space") ? 0.31 : !strcmp(s, "enter") || !strcmp(s, "tab") || !strcmp(s, "back") ? 0.27 : s[0] == 's' || s[0] == 'c' ? 0.26 : 0.22; }
/* a key h high in the middle of (cx, cy): its face, and under a thin gap the edge towards the player */
static int key(const Face *f, PShape *o, const char *tok, double cx, double cy, double h) {
    int flat = h < 300;   /* one of four in a small space: no edge, a larger letter */
    double r = h * (flat ? 0.16 : 0.185), rim = flat ? 0 : h * 0.075, gap = flat ? 0 : h * 0.05, x0 = cx - h / 2, x1 = cx + h / 2, y0 = cy - h / 2, y1 = cy + h / 2, k = r * 0.4477;
    ps_round(o, x0, y0 + rim + gap, x1, y1, r, r, 0);
    if (!flat) {
        ps_move(o, x0, y0 + r), ps_curve(o, x0, y0 + k, x0 + k, y0, x0 + r, y0), ps_line(o, x1 - r, y0), ps_curve(o, x1 - k, y0, x1, y0 + k, x1, y0 + r);
        ps_line(o, x1, y0 + r + rim), ps_curve(o, x1, y0 + k + rim, x1 - k, y0 + rim, x1 - r, y0 + rim), ps_line(o, x0 + r, y0 + rim);
        ps_curve(o, x0 + k, y0 + rim, x0, y0 + k + rim, x0, y0 + r + rim);
    }
    const char *sg;
    char t[32];
    key_label(tok, &sg, t, sizeof t);
    double ty = (y0 + rim + gap + y1) / 2;
    if (sg) { sign(o, sg, cx, ty, h * sign_size(sg) * (flat ? 1.35 : 1), 1); return 1; }
    size_t n = strlen(t);
    return word(f, o, t, cx, ty, h * (n == 1 ? flat ? 0.68 : h < 400 ? 0.56 : 0.50 : n == 3 ? 0.36 : 0.33), h * (n == 1 ? flat ? 0.78 : 0.70 : 0.84), 1);
}
/* a mouse, outlined like the unlit buttons of the game's d-pad, the button meant filled */
static int mouse(const Face *f, PShape *o, const char *tok, double cx, double cy, double h) {
    double w = h * 0.70, t = h * 0.078, x0 = cx - w / 2, x1 = cx + w / 2, y0 = cy - h / 2, y1 = cy + h / 2, r = w / 2, split = cy + h * 0.06, m = t * 0.42;
    ps_round(o, x0, y0, x1, y1, r * 0.96, r * 0.96, 0);
    double ri = r * 0.96 - t, kk = ri * 0.4477, xi0 = x0 + t, xi1 = x1 - t, yi0 = y0 + t, yi1 = y1 - t;
    int left = !uit_stricmp(tok, "MouseLeft"), right = !uit_stricmp(tok, "MouseRight"), mid = !uit_stricmp(tok, "MouseMiddle");
    int side = !uit_stricmp(tok, "MouseBack") ? 4 : !uit_stricmp(tok, "MouseForward") ? 5 : 0;
    /* the hollow parts: the body under the line, and the buttons that are not meant */
    PShape s = {0};
    double top = left || right || mid ? split - m : yi1;
    if (left || right || mid) {
        ps_move(&s, xi0 + ri, yi0), ps_line(&s, xi1 - ri, yi0), ps_curve(&s, xi1 - kk, yi0, xi1, yi0 + kk, xi1, yi0 + ri), ps_line(&s, xi1, top), ps_line(&s, xi0, top);
        ps_line(&s, xi0, yi0 + ri), ps_curve(&s, xi0, yi0 + kk, xi0 + kk, yi0, xi0 + ri, yi0);
        if (!left) ps_move(&s, xi0, split + m), ps_line(&s, cx - m, split + m), ps_line(&s, cx - m, yi1), ps_line(&s, xi0 + ri, yi1), ps_curve(&s, xi0 + kk, yi1, xi0, yi1 - kk, xi0, yi1 - ri);
        if (!right) ps_move(&s, cx + m, split + m), ps_line(&s, xi1, split + m), ps_line(&s, xi1, yi1 - ri), ps_curve(&s, xi1, yi1 - kk, xi1 - kk, yi1, xi1 - ri, yi1), ps_line(&s, cx + m, yi1);
    } else ps_round(&s, xi0, yi0, xi1, yi1, ri, ri, 0);
    ps_add(o, &s, 1, 0, 0, 1);
    ps_free(&s);
    if (mid) {   /* the wheel, large */
        double wx = w * 0.115, a = split + h * 0.02, b = yi1 - h * 0.05;
        ps_round(o, cx - wx - t * 0.55, a - t * 0.55, cx + wx + t * 0.55, b + t * 0.55, wx, wx, 1);
        ps_round(o, cx - wx, a, cx + wx, b, wx, wx, 0);
    }
    if (side) {
        char d[2] = {(char)('0' + side), 0};
        return word(f, o, d, cx, cy, h * 0.42, w * 0.6, 0);
    }
    return 1;
}
static int one(const Face *f, PShape *o, const char *tok, double cx, double cy, double h) {
    if (!tok[0]) return 0;
    return (!uit_strnicmp5(tok, "Mouse") ? mouse : key)(f, o, tok, cx, cy, h);
}
/* up, left, down, right as they lie on a keyboard, those in dir */
static int four(const Face *f, PShape *o, const char *const t[4], int dir, PBox b) {
    double w = b.x1 - b.x0, h = b.y1 - b.y0, cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2;
    int n = !!(dir & D_UP) + !!(dir & D_DOWN) + !!(dir & D_LEFT) + !!(dir & D_RIGHT);
    if (n == 1) return one(f, o, t[dir & D_UP ? 0 : dir & D_LEFT ? 1 : dir & D_DOWN ? 2 : 3], cx, cy, w < h ? (w < FULL ? w : FULL) : h < FULL ? h : FULL);
    if (n == 2) {
        double s = (w - 24) / 2 < FULL * 0.8 ? (w - 24) / 2 : FULL * 0.8;
        if (s > h) s = h;
        return one(f, o, t[dir & D_UP ? 0 : 1], cx - s / 2 - 12, cy, s) && one(f, o, t[dir & D_UP ? 2 : 3], cx + s / 2 + 12, cy, s);
    }
    double g = 26, s = (w - 2 * g) / 3 < (h - g) / 2 ? (w - 2 * g) / 3 : (h - g) / 2, y = cy + s / 2 + g / 2, z = cy - s / 2 - g / 2;
    return one(f, o, t[0], cx, y, s) && one(f, o, t[1], cx - s - g, z, s) && one(f, o, t[2], cx, z, s) && one(f, o, t[3], cx + s + g, z, s);
}
/* the keyboard's picture of prompt id within b */
static int art(const Face *f, PShape *o, int id, PBox b) {
    static const char *const wasd[4] = {"W", "A", "S", "D"}, *const arrows[4] = {"Up", "Left", "Down", "Right"};
    double w = b.x1 - b.x0, h = b.y1 - b.y0, cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2, side = w < h ? w : h;
    char tok[4][32];
    if (side > FULL) side = FULL;
    if (id <= PB_BOUND) return key_token(id, tok[0], sizeof tok[0]), one(f, o, tok[0], cx, cy, side);
    if (id < ID_STICK) {
        static const uint8_t dirs[] = {D_ALL, D_UP, D_DOWN, D_LEFT, D_RIGHT, D_UP | D_DOWN, D_LEFT | D_RIGHT};
        static const int ks[4] = {K_DUP, K_DLEFT, K_DDOWN, K_DRIGHT};
        const char *t[4];
        for (int i = 0; i < 4; i++) key_token(ks[i], tok[i], sizeof tok[i]), t[i] = tok[i];
        return four(f, o, t, dirs[id - PB_DPAD], b);
    }
    if (id >= ID_LETTER) return 0;
    int st = id - ID_STICK, dir = kStick[st].dir, left = kStick[st].stick == 'L';
    if (dir == D_PRESS) return key_token(left ? K_LSTICK : K_RSTICK, tok[0], sizeof tok[0]), one(f, o, tok[0], cx, cy, side);
    return four(f, o, left ? wasd : arrows, dir, b);   /* the arrows are the right stick everywhere; the mouse only where it turns the camera */
}
/* the faded letters: no key around them. (cx, cy): the middle; k: how large the font is drawn */
static int letter_art(const Face *f, PShape *o, int b, double cx, double cy, double maxw) {
    char tok[32], t[32];
    const char *sg;
    key_token(b, tok, sizeof tok);
    if (!tok[0]) return 0;
    if (!uit_strnicmp5(tok, "Mouse")) return mouse(f, o, tok, cx, cy, f->cap * 1.12);
    key_label(tok, &sg, t, sizeof t);
    if (sg) { sign(o, sg, cx, cy, f->cap * (sign_size(sg) * 1.9), 0); return 1; }
    return word(f, o, t, cx, cy, strlen(t) == 1 ? f->cap : f->cap * 0.72, maxw, 0);
}

/* ======================================== what to look for ======================================== */
typedef struct {
    PBox box;                  /* the glyph's bounds, font units (the letters: its width in x1) */
    double k;                  /* pixels a unit */
    int id, w, h, ox, oy;      /* the picture: w x h pixels, the glyph's origin at (ox, oy) up from the lower left */
    uint8_t *px;               /* as the game draws it, row 0 the lowest (the font texture is upside down) */
    uint8_t *lo, *hi;          /* the least and the most of px within a pixel: the game's font renderer moves edges to whole pixels */
    uint8_t *look[2];          /* the controller's (NULL: px as it is in the texture) and the keyboard's */
    struct { short x, y; uint8_t v; } probe[12];
} Tmpl;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static Tmpl g_t[NID];
static int g_nt;
typedef struct { size_t n; uint64_t hash; int id, w; uint8_t *kb; } Img;   /* kb: the keyboard's, w x w */
static Img g_img[64];
static int g_nimg;
static uint8_t *g_letters;     /* a copy of the text font, for pictures of archives read after it */
static size_t g_letters_n;

typedef struct { int x, y, t; uint8_t *own; int l, r, b, u; } Found;   /* l r b u: border lines that are not its own (a neighbour's edge) */
                                                                         /* own: the texture's bytes there (the game's picture), for the way back */
/* [UIT 0596] More than one large R8 texture of one level can be about (a new font texture after a language change, a mask of the
   game's): each has its own finds, and only its own are drawn over it. The one with none, or the one used longest ago, makes room. */
typedef struct { uint64_t key, used; int w, h, nf; uint8_t *px; Found f[256]; } Atlas;   /* px: the texture as the game last wrote it */
static Atlas g_at[3];
static void atlas_clear(Atlas *a) { for (int i = 0; i < a->nf; i++) free(a->f[i].own); free(a->px), a->px = NULL, a->nf = 0, a->key = 0; }
static void atlas_forget(int t) {   /* a template that is not the same any more */
    for (size_t k = 0; k < sizeof g_at / sizeof *g_at; k++)
        for (int i = 0; i < g_at[k].nf;) if (g_at[k].f[i].t == t) free(g_at[k].f[i].own), g_at[k].f[i] = g_at[k].f[--g_at[k].nf]; else i++;
}
static Atlas *atlas_of(uint64_t key) {
    static uint64_t n;
    for (size_t k = 0; k < sizeof g_at / sizeof *g_at; k++) if (g_at[k].px && g_at[k].key == key) { g_at[k].used = ++n; return &g_at[k]; }
    return NULL;
}
static Atlas *atlas_new(uint64_t key, int w, int h) {
    Atlas *a = &g_at[0];
    for (size_t k = 1; k < sizeof g_at / sizeof *g_at; k++) {
        Atlas *b = &g_at[k];
        int ra = !a->px ? 0 : !a->nf ? 1 : 2, rb = !b->px ? 0 : !b->nf ? 1 : 2;
        if (rb < ra || (rb == ra && b->used < a->used)) a = b;
    }
    atlas_clear(a);
    a->px = calloc((size_t)w, (size_t)h), a->w = w, a->h = h, a->key = key;
    return a->px ? atlas_of(key) : NULL;
}

static uint8_t *shape_px(const PShape *s, double k, int ox, int oy, int w, int h) {
    uint8_t *p = malloc((size_t)w * h);
    if (p) ps_raster(s, k, ox, oy, w, h, 1, p);
    return p;
}
static void tmpl_free(Tmpl *t) { free(t->px), free(t->lo), free(t->hi), free(t->look[0]), free(t->look[1]); }
static void look_keys(const Face *f, Tmpl *t) {   /* the keyboard's picture, from the keys as they are now */
    PShape s = {0};
    int ok = t->id >= ID_LETTER ? letter_art(f, &s, t->id - ID_LETTER, t->box.x1 / 2, f->cap / 2, t->box.x1 * 0.86) : art(f, &s, t->id, t->box);
    if (!t->look[1]) t->look[1] = malloc((size_t)t->w * t->h);
    if (t->look[1]) {
        if (ok) ps_raster(&s, t->k, t->ox, t->oy, t->w, t->h, 1, t->look[1]);
        else memcpy(t->look[1], t->look[0] ? t->look[0] : t->px, (size_t)t->w * t->h);
    }
    ps_free(&s);
}
static void img_keys(const Face *f, Img *g) {
    PShape s = {0};
    double k = g->w * 0.889 / FULL, half = g->w / 2.0 / k - 24;   /* the round buttons fill 96 of the picture's 108 pixels */
    uint8_t *p = malloc((size_t)g->w * g->w);
    if (p && art(f, &s, g->id, (PBox){(float)-half, (float)(CY - half), (float)half, (float)(CY + half)})) ps_raster(&s, k, g->w / 2.0, g->w / 2.0 - CY * k, g->w, g->w, 0, p);
    else free(p), p = NULL;
    free(g->kb), g->kb = p;
    ps_free(&s);
}
/* base: what the game draws; own: the controller's look where that is something else; at k pixels a unit */
static int tmpl_add(const Face *f, int id, const PShape *base, const PShape *own, double k, int advance) {
    PBox b = ps_bounds(base);
    int x0 = (int)floor(b.x0 * k), y0 = (int)floor(b.y0 * k), w = (int)ceil(b.x1 * k) - x0, h = (int)ceil(b.y1 * k) - y0;
    if (w < 8 || h < 8 || w > 256 || h > 256) return 0;
    Tmpl t = {.box = own ? (PBox){0, 0, (float)advance, 0} : b, .k = k, .id = id, .w = w, .h = h, .ox = -x0, .oy = -y0,
              .px = shape_px(base, k, -x0, -y0, w, h), .look = {own ? shape_px(own, k, -x0, -y0, w, h) : NULL, NULL}};
    if (t.px) look_keys(f, &t);
    t.lo = malloc((size_t)w * h), t.hi = malloc((size_t)w * h);
    if (!t.px || !t.lo || !t.hi || (own && !t.look[0]) || !t.look[1]) { tmpl_free(&t); return 0; }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int lo = 255, hi = 0;
            for (int j = y - 1; j <= y + 1; j++) for (int i = x - 1; i <= x + 1; i++) {
                int v = i < 0 || j < 0 || i >= w || j >= h ? 0 : t.px[j * w + i];
                if (v < lo) lo = v;
                if (v > hi) hi = v;
            }
            t.lo[y * w + x] = (uint8_t)lo, t.hi[y * w + x] = (uint8_t)hi;
        }
    unsigned r = 12345;   /* a few pixels that are clearly on or off, spread over it */
    for (int i = 0, tries = 0; i < 12; tries++) {
        r = r * 1103515245u + 12345u;
        int p = (int)((r >> 8) % (unsigned)(w * h)), v = t.px[p];
        if ((i & 1 ? t.hi[p] != 0 : t.lo[p] != 255) && tries < 4000) continue;
        t.probe[i].x = (short)(p % w), t.probe[i].y = (short)(p / w), t.probe[i].v = (uint8_t)v, i++;
    }
    for (int i = 0; i < g_nt; i++) if (g_t[i].id == id) {
        if (g_t[i].w != w || g_t[i].h != h || memcmp(g_t[i].px, t.px, (size_t)w * h)) atlas_forget(i);   /* [UIT 0596] its finds have the old size */
        tmpl_free(&g_t[i]);
        g_t[i] = t;
        return 1;
    }
    if (g_nt == NID) { tmpl_free(&t); return 0; }
    g_t[g_nt++] = t;
    return 1;
}

/* ======================================== the files ======================================== */
static uint8_t *font_of(const uint8_t *d, const RomfixMember *m, size_t *n) {   /* a decoded copy of a .bfotf */
    size_t bn = m->hi - m->lo;
    uint8_t *b = bn > 16 ? malloc(bn) : NULL;
    if (!b) return NULL;
    memcpy(b, d + m->lo, bn);
    if (!prompts_bfotf_xor(b, bn) || memcmp(b + 8, "OTTO", 4)) { free(b); return NULL; }
    memmove(b, b + 8, bn - 8), *n = bn - 8;
    return b;
}
#define BUTTON_PX 75.0   /* the sizes the game draws them at: fcpx/External_00 and fcpx/Normal_00 (a float at 0x14) */
#define LETTER_PX 45.0
static double fcpx_size(const uint8_t *d, const RomfixMember *m, double def) {
    float v = 0;
    if (m && m->hi - m->lo >= 0x18 && !memcmp(d + m->lo, "FCPX", 4)) memcpy(&v, d + m->lo + 0x14, 4);
    return v >= 8 && v <= 400 ? v : def;
}
void prompt_live_fonts(const uint8_t *d, size_t n, const PromptMap *map) {
    if (!prompt_live_on()) return;
    RomfixMember *m = NULL, *ext = NULL, *normal = NULL, *text = NULL, *extc = NULL;
    int nm = romfix_sarc(d, n, &m);
    for (int i = 0; i < nm; i++) {
        if (!strcmp(m[i].name, "scft/External.bfotf")) ext = &m[i];
        if (!strcmp(m[i].name, "fcpx/Normal_00.bfcpx")) normal = &m[i];
        if (!strcmp(m[i].name, "fcpx/External_00.bfcpx")) extc = &m[i];
    }
    /* the text font: the one Normal_00 names that is not the signs' */
    for (size_t p = normal ? normal->lo : 0; normal && !text && p + 8 < normal->hi; p++)
        for (int i = 0; i < nm && !text; i++) {
            const char *nam = strrchr(m[i].name, '/') ? strrchr(m[i].name, '/') + 1 : m[i].name;
            size_t l = strlen(nam);
            if (l > 6 && !strcmp(nam + l - 6, ".bfotf") && strcmp(nam, "Symbol.bfotf") && p + l < normal->hi && !memcmp(d + p, nam, l)) text = &m[i];
        }
    size_t en = 0, tn = 0;
    uint8_t *eo = ext ? font_of(d, ext, &en) : NULL, *to = text ? font_of(d, text, &tn) : NULL;
    Face f;
    pthread_mutex_lock(&mu);
    if (!eo) LOG("the button font could not be read: the buttons stay the controller's");
    if (!to || !face_open(&f, to, tn)) {
        LOG("%s: the prompts stay the controller's", !to ? "the text font was not found" : "the text font could not be read");
        goto done;
    }
    double bk = fcpx_size(d, extc, BUTTON_PX) / 1000, lk = fcpx_size(d, normal, LETTER_PX) / 1000;
    int buttons = 0, letters = 0;
    for (int id = 0; eo && id < ID_LETTER; id++) {
        PShape base;
        if (!prompts_outline(eo, en, id < PB_COUNT ? kCp[id] : kStick[id - ID_STICK].cp, &base, NULL)) continue;
        buttons += tmpl_add(&f, id, &base, NULL, bk, 0);
        ps_free(&base);
    }
    for (int b = 0; b < 4; b++) {
        PShape base, pad, own = {0};
        int adv = 1000, pa = 0;
        uint16_t ch = map && map->letter[b] ? map->letter[b] : (uint16_t)"ABXY"[b];
        if (!prompts_outline(to, tn, kStandIn[b], &base, &adv)) continue;
        if (prompts_outline(to, tn, ch, &pad, &pa)) {   /* the letter where the text would have it: centred by its width */
            ps_add(&own, &pad, 1, (adv - pa) / 2.0, 0, 0);
            letters += tmpl_add(&f, ID_LETTER + b, &base, &own, lk, adv);
            ps_free(&pad);
        }
        ps_free(&base), ps_free(&own);
    }
    LOG("%s: %d buttons and %d letters ready", mode() == 2 ? "always the keyboard's" : "they follow what you play with", buttons, letters);
    free(g_letters);
    g_letters = to, g_letters_n = tn, to = NULL;
    f.otf = g_letters;
    for (int i = 0; i < g_nimg; i++) img_keys(&f, &g_img[i]);   /* pictures read before the fonts */
done:
    pthread_mutex_unlock(&mu);
    free(eo), free(to), free(m);
}
static uint64_t bytes_hash(const uint8_t *p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull ^ n;
    for (; n >= 8; p += 8, n -= 8) { uint64_t v; memcpy(&v, p, 8); h = (h ^ v) * 0x9E3779B97F4A7C15ull, h ^= h >> 29; }
    for (; n; p++, n--) h = (h ^ *p) * 0x100000001b3ull;
    return h;
}
void prompt_live_image(int button, int variant, const uint8_t *tiled, size_t n, int w, int h) {
    int id = button;
    if (button == PL_LSTICK) {   /* Nt_KeyTexLSt_00: pushed up, _01: as it is */
        uint32_t cp = variant ? 0xE05E : 0xE052;
        for (int i = 0; i < NSTICK; i++) if (kStick[i].cp == cp) id = ID_STICK + i;
    } else if (button < 0 || button > PB_BOUND) return;
    if (!prompt_live_on() || w != h || w < 16 || w > 512) return;
    uint64_t hash = bytes_hash(tiled, n);
    pthread_mutex_lock(&mu);
    int at = 0;
    while (at < g_nimg && !(g_img[at].n == n && g_img[at].hash == hash)) at++;
    if (at == g_nimg && at < (int)(sizeof g_img / sizeof *g_img)) {
        g_img[g_nimg++] = (Img){n, hash, id, w, NULL};
        Face f;
        if (g_letters && face_open(&f, g_letters, g_letters_n)) img_keys(&f, &g_img[at]);
    }
    pthread_mutex_unlock(&mu);
}
int prompt_live_image_find(const uint8_t *tiled, size_t n) {
    int r = -1;
    pthread_mutex_lock(&mu);
    int any = 0;
    for (int i = 0; i < g_nimg; i++) any |= g_img[i].n == n;
    if (any) {
        uint64_t h = bytes_hash(tiled, n);
        for (int i = 0; i < g_nimg && r < 0; i++) if (g_img[i].n == n && g_img[i].hash == h) r = i;
    }
    pthread_mutex_unlock(&mu);
    return r;
}
int prompt_live_image_px(int i, uint8_t *out, size_t n) {
    int ok = 0;
    pthread_mutex_lock(&mu);
    if (i >= 0 && i < g_nimg && prompt_live_keyboard() && g_img[i].kb && n == (size_t)g_img[i].w * g_img[i].w) memcpy(out, g_img[i].kb, n), ok = 1;
    pthread_mutex_unlock(&mu);
    return ok;
}
static void keys_again(void) {   /* mu held */
    Face f;
    if (!g_letters || !face_open(&f, g_letters, g_letters_n)) return;
    for (int i = 0; i < g_nt; i++) look_keys(&f, &g_t[i]);
    for (int i = 0; i < g_nimg; i++) img_keys(&f, &g_img[i]);
    atomic_fetch_add(&g_gen, 1);
}
void prompt_live_keys(const char *(*value)(void *, const char *env), void *ctx) {
    if (!prompt_live_on()) return;
    int changed = 0;
    pthread_mutex_lock(&mu);
    for (int k = 0; k < 16; k++) {
        const char *v = value(ctx, prompt_key_names[k].env);
        if (!v || !strcmp(v, g_keys[k])) continue;
        snprintf(g_keys[k], sizeof g_keys[k], "%s", v), changed = 1;
    }
    if (changed) keys_again();
    pthread_mutex_unlock(&mu);
}
void prompt_live_mouse(int on) {
    pthread_mutex_lock(&mu);
    if (g_mouse != !!on) { g_mouse = !!on; if (prompt_live_on()) keys_again(); }
    pthread_mutex_unlock(&mu);
}

/* ======================================== the font texture ======================================== */
static int match(const Atlas *g, const Tmpl *t, int x, int y) {   /* the mean difference (tenths), -1: not it */
    const uint8_t *a = g->px + (size_t)y * g->w + x;
    for (int i = 0; i < 12; i++) if (abs(a[(size_t)t->probe[i].y * g->w + t->probe[i].x] - t->probe[i].v) > 60) return -1;
    long sum = 0, off = 0;
    int bad = 0;
    for (int r = 0; r < t->h; r++) {
        const uint8_t *p = a + (size_t)r * g->w, *q = t->px + (size_t)r * t->w, *lo = t->lo + (size_t)r * t->w, *hi = t->hi + (size_t)r * t->w;
        for (int c = 0; c < t->w; c++) {
            int e = p[c] < lo[c] ? lo[c] - p[c] : p[c] > hi[c] ? p[c] - hi[c] : 0;
            sum += abs(p[c] - q[c]), off += e, bad += e > 64;
        }
        if (bad * 100 > t->w * t->h) return -1;
    }
    return off * 10 > 25L * t->w * t->h || sum > 30L * t->w * t->h ? -1 : (int)(sum * 10 / (t->w * t->h));
}
void prompt_live_atlas(uint64_t key, int w, int h, int y0, int y1, const uint8_t *rows) {
    if (y0 < 0 || y1 > h || y1 <= y0) return;
    pthread_mutex_lock(&mu);
    Atlas *g = atlas_of(key);
    if (g && (g->w != w || g->h != h)) atlas_clear(g), g = NULL;
    if (!g) g = atlas_new(key, w, h);
    if (!g) { pthread_mutex_unlock(&mu); return; }
    int cx0 = w, cx1 = 0, cy0 = h, cy1 = 0;   /* what changed */
    for (int y = y0; y < y1; y++) {
        const uint8_t *n = rows + (size_t)(y - y0) * w;
        uint8_t *o = g->px + (size_t)y * w;
        if (!memcmp(n, o, (size_t)w)) continue;
        int a = 0, b = w;
        while (n[a] == o[a]) a++;
        while (n[b - 1] == o[b - 1]) b--;
        if (a < cx0) cx0 = a;
        if (b > cx1) cx1 = b;
        if (y < cy0) cy0 = y;
        cy1 = y + 1;
        memcpy(o + a, n + a, (size_t)(b - a));
    }
    if (cx1 > cx0) {
        for (int i = 0; i < g->nf;) {   /* those it touches are looked at again */
            const Tmpl *t = &g_t[g->f[i].t];
            if (g->f[i].x < cx1 && g->f[i].x + t->w > cx0 && g->f[i].y < cy1 && g->f[i].y + t->h > cy0) free(g->f[i].own), g->f[i] = g->f[--g->nf];
            else i++;
        }
        for (int k = 0; k < g_nt; k++) {
            const Tmpl *t = &g_t[k];
            int ax = cx0 - t->w + 1 < 0 ? 0 : cx0 - t->w + 1, bx = cx1 > w - t->w ? w - t->w + 1 : cx1;
            int ay = cy0 - t->h + 1 < 0 ? 0 : cy0 - t->h + 1, by = cy1 > h - t->h ? h - t->h + 1 : cy1;
            for (int y = ay; y < by; y++) {
                const uint8_t *row = g->px + (size_t)(y + t->probe[0].y) * w + t->probe[0].x;   /* a pixel that is on */
                for (int x = ax; x < bx; x++) {
                    if (row[x] < 207) continue;
                    int e = match(g, t, x, y);
                    if (e < 0) continue;
                    int at = -1;   /* two that look alike (L and R on their sticks): the closer one */
                    for (int i = 0; i < g->nf && at < 0; i++) if (abs(g->f[i].x - x) < 8 && abs(g->f[i].y - y) < 8) at = i;
                    if (at >= 0 && match(g, &g_t[g->f[at].t], g->f[at].x, g->f[at].y) <= e) continue;
                    if (at < 0 && g->nf == (int)(sizeof g->f / sizeof *g->f)) continue;
                    uint8_t *own = malloc((size_t)t->w * t->h);
                    if (!own) continue;
                    for (int r = 0; r < t->h; r++) memcpy(own + (size_t)r * t->w, g->px + (size_t)(y + r) * w + x, (size_t)t->w);
                    if (at >= 0) free(g->f[at].own); else at = g->nf++;
                    Found f = {x, y, k, own, 0, 0, 0, 0};
                    for (int r = 0; r < t->h; r++) f.l |= own[r * t->w] > 8 && t->px[r * t->w] < 8 && t->px[r * t->w + 1] < 8, f.r |= own[(r + 1) * t->w - 1] > 8 && t->px[(r + 1) * t->w - 1] < 8 && t->px[(r + 1) * t->w - 2] < 8;
                    for (int c = 0; c < t->w; c++) f.b |= own[c] > 8 && t->px[c] < 8 && t->px[t->w + c] < 8, f.u |= own[(t->h - 1) * t->w + c] > 8 && t->px[(t->h - 1) * t->w + c] < 8 && t->px[(t->h - 2) * t->w + c] < 8;
                    g->f[at] = f;
                }
            }
        }
        static int said;
        for (int i = 0; i < g->nf && said < 24; i++)
            if (g->f[i].x < cx1 && g->f[i].x + g_t[g->f[i].t].w > cx0 && g->f[i].y < cy1 && g->f[i].y + g_t[g->f[i].t].h > cy0)
                said++, LOG("prompt %d found in the font texture at %d,%d", g_t[g->f[i].t].id, g->f[i].x, g->f[i].y);
    }
    pthread_mutex_unlock(&mu);
}
void prompt_live_atlas_paint(uint64_t key, int back, void (*draw)(void *, const PromptPaint *), void *ctx) {
    int kb = prompt_live_keyboard();
    pthread_mutex_lock(&mu);
    const Atlas *g = atlas_of(key);
    for (int i = 0; g && i < g->nf; i++) {
        const Found *f = &g->f[i];
        const Tmpl *t = &g_t[f->t];
        const uint8_t *p = kb ? t->look[1] : t->look[0] ? t->look[0] : back ? f->own : NULL;
        if (p) draw(ctx, &(PromptPaint){f->x + f->l, f->y + f->b, t->w - f->l - f->r, t->h - f->b - f->u, t->w, p + (size_t)f->b * t->w + f->l});
    }
    pthread_mutex_unlock(&mu);
}

/* ======================================== tests ======================================== */
int prompt_live_art(int id, int w, int h, double scale, uint8_t *out) {
    Face f;
    if (!g_letters || !face_open(&f, g_letters, g_letters_n)) return 0;
    PShape s = {0};
    double hw = w / 2.0 / scale - 10, hh = h / 2.0 / scale - 10;
    int ok = id >= ID_LETTER ? letter_art(&f, &s, id - ID_LETTER, 0, CY, 2 * hw) : art(&f, &s, id, (PBox){(float)-hw, (float)(CY - hh), (float)hw, (float)(CY + hh)});
    if (ok) ps_raster(&s, scale, w / 2.0, h / 2.0 - CY * scale, w, h, 0, out);
    ps_free(&s);
    return ok;
}
void prompt_live_reset(void) {
    for (int i = 0; i < g_nt; i++) tmpl_free(&g_t[i]);
    for (size_t k = 0; k < sizeof g_at / sizeof *g_at; k++) atlas_clear(&g_at[k]);
    for (int i = 0; i < g_nimg; i++) free(g_img[i].kb);
    g_nt = g_nimg = 0, free(g_letters), g_letters = NULL;
    memset(g_keys, 0, sizeof g_keys), g_mouse = -1, atomic_store(&g_mode, -1), atomic_store(&g_kb, 0);
}
