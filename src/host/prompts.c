/* [UIT 0452] Button prompts that match the controller: see prompts.h.
 *
 * The file formats (the button font's code points, the bfotf wrapper, the texture names, R8 block-linear images and
 * the one-letter panes) follow valentderah/totk-pc-recomp tools/make_romfs_patches.py and tools/button_icons.py
 * (reference commit on main, November 2026; MIT, Copyright (c) 2026 Valiantsin Dzerakh, licenses/valentderah-totk-recomp.txt),
 * themselves adapted from MacNativeGames (MIT). That tool rebuilds the files once with fontTools at setup; this is
 * our own C, run in memory on the player's files at start-up. A font glyph that grows first takes its room from the
 * glyphs it replaces (the CFF CharStrings data between them is laid out again, the file keeps its size). [UIT 0458]
 * When that is not enough (the game's glyphs share their outlines through subroutines and are small), the font is
 * written again with a larger CharStrings INDEX and the archive grows, but only by as much as fs.c raised its resource
 * size table entry (prompts_set_font_room). The icons are our own (prompt_icons.h). */
#include "prompts.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prompt_icons.h"
#include "prompt_live.h"
#include "uit_str.h"
#include "../runtime/logline.h"
#define LOG(...) uit_logline("[totk] button prompts: " __VA_ARGS__)

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void wbe16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8), p[1] = (uint8_t)v; }
static void wbe32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v; }

/* ======================================== the style ======================================== */
static int (*detector)(void);
void uit_prompts_set_detector(int (*detect)(void)) { detector = detect; }
static const char *const kNames[] = {"switch", "xbox", "ps4", "ps5"};
const char *uit_prompts_name(int s) { return s >= 0 && s < 4 ? kNames[s] : "switch"; }
static int parse_style(const char *v) {
    for (int i = 0; v && i < 4; i++) if (!uit_stricmp(v, kNames[i])) return i;
    return -1;
}
static void remember_path(char *out, size_t cap) {
    const char *dir = getenv("TOTK_PROFILE_DIR");   /* as runtime_profile_dir (account.c) */
    snprintf(out, cap, "%s/button-prompts-auto.txt", dir && *dir ? dir : "userdata");
}
static pthread_once_t style_once = PTHREAD_ONCE_INIT;
static int style_v;
static void style_init(void) {
    const char *v = getenv("TOTK_BUTTON_PROMPTS");
    style_v = UIT_PROMPTS_SWITCH;
    if (v && !uit_stricmp(v, "switch")) return;
    if (!v || !*v || !strcmp(v, "-")) v = "auto";   /* [UIT 0453] Auto is the default */
    int s = parse_style(v);
    if (s >= 0) { style_v = s; LOG("%s (Game > Controller > Button prompts)", kNames[s]); return; }
    if (uit_stricmp(v, "auto")) { LOG("TOTK_BUTTON_PROMPTS=%s is not a style this build knows: the Switch buttons stay", v); return; }
    char path[1100];
    remember_path(path, sizeof path);
    int d = detector ? detector() : -1;
    if (d >= 0 && d < 4) {
        style_v = d;
        FILE *f = fopen(path, "wb");
        if (f) { fprintf(f, "%s\n", kNames[d]); fclose(f); }
        LOG("Auto: %s, from the controller connected at start (restart the game after changing controllers)", kNames[d]);
        return;
    }
    FILE *f = fopen(path, "rb");
    char buf[32] = "";
    if (f) {
        if (!fgets(buf, sizeof buf, f)) buf[0] = 0;
        fclose(f);
    }
    buf[strcspn(buf, "\r\n ")] = 0;
    s = parse_style(buf);
    if (s >= 0) { style_v = s; LOG("Auto: no controller connected at start; %s, the last one Auto saw", kNames[s]); return; }
    LOG("Auto: no controller connected at start and none seen before: the Switch buttons stay");
}
int uit_prompts_style(void) { pthread_once(&style_once, style_init); return style_v; }

/* ======================================== which picture each Switch button gets ======================================== */
static const char *const kPadKeys[PB_BOUND + 1] = {"TOTK_PAD_A", "TOTK_PAD_B", "TOTK_PAD_X", "TOTK_PAD_Y", "TOTK_PAD_L",
                                                   "TOTK_PAD_R", "TOTK_PAD_ZL", "TOTK_PAD_ZR", "TOTK_PAD_PLUS", "TOTK_PAD_MINUS"};
/* the defaults of input_map.h kUitButtons (tools/tests/test_prompts.c checks they agree) */
static const char *const kPadDefs[PB_BOUND + 1] = {"east", "south", "north", "west", "leftshoulder", "rightshoulder",
                                                   "lefttrigger", "righttrigger", "start", "back"};
static const char *const kDpadKeys[4] = {"TOTK_PAD_DUP", "TOTK_PAD_DDOWN", "TOTK_PAD_DLEFT", "TOTK_PAD_DRIGHT"};
static const char *const kDpadDefs[4] = {"dpup", "dpdown", "dpleft", "dpright"};
/* the names of PB_* for the log */
static const char *const kPbNames[PB_COUNT] = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "PLUS", "MINUS",
                                               "D-pad", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "D-pad up/down", "D-pad left/right"};
static const char *env_get(const char *k) { return getenv(k); }
/* the first controller input bound to key (its default when unset) */
static void first_input(const char *(*get)(const char *), const char *key, const char *def, char *tok, size_t cap) {
    const char *v = get(key);
    if (!v || !*v) v = def;
    size_t k = 0;
    while (*v == ' ') v++;
    while (*v && *v != ',' && *v != ' ' && k + 1 < cap) tok[k++] = *v++;
    tok[k] = 0;
}
/* [UIT 0459] the character the one-letter panes show for a PlayStation symbol (the game's text font has these) */
static uint16_t ps_char(int icon) {
    return icon == PI_PS_CROSS ? 0x00D7 : icon == PI_PS_CIRCLE ? 0x25CB : icon == PI_PS_SQUARE ? 0x25A1 : icon == PI_PS_TRIANGLE ? 0x25B3 : 0;
}

int prompts_map(int style, const char *(*get)(const char *), PromptMap *m) {
    memset(m->game, -1, sizeof m->game);
    memset(m->icon, -1, sizeof m->icon);
    memset(m->letter, 0, sizeof m->letter);
    m->style = style;
    if (style <= UIT_PROMPTS_SWITCH || style > UIT_PROMPTS_PS5) return 0;
    if (!get) get = env_get;
    int ps = style != UIT_PROMPTS_XBOX, changed = 0;
    for (int b = 0; b <= PB_BOUND; b++) {
        char tok[32];
        first_input(get, kPadKeys[b], kPadDefs[b], tok, sizeof tok);
        int game = -1, icon = -1;
        if (!uit_stricmp(tok, "south")) game = PB_A, icon = PI_PS_CROSS;
        else if (!uit_stricmp(tok, "east")) game = PB_B, icon = PI_PS_CIRCLE;
        else if (!uit_stricmp(tok, "west")) game = PB_X, icon = PI_PS_SQUARE;
        else if (!uit_stricmp(tok, "north")) game = PB_Y, icon = PI_PS_TRIANGLE;
        else if (!uit_stricmp(tok, "leftshoulder")) icon = ps ? PI_PS_L1 : PI_XB_LB;
        else if (!uit_stricmp(tok, "rightshoulder")) icon = ps ? PI_PS_R1 : PI_XB_RB;
        else if (!uit_stricmp(tok, "lefttrigger")) icon = ps ? PI_PS_L2 : PI_XB_LT;
        else if (!uit_stricmp(tok, "righttrigger")) icon = ps ? PI_PS_R2 : PI_XB_RT;
        else if (!uit_stricmp(tok, "start")) icon = ps ? PI_PS_OPTIONS : PI_XB_MENU;
        else if (!uit_stricmp(tok, "back")) icon = style == UIT_PROMPTS_PS5 ? PI_PS5_CREATE : ps ? PI_PS4_SHARE : PI_XB_VIEW;
        /* else: unbound or a button with no picture of its own (a paddle, the touchpad): the game's picture stays */
        if (ps) game = -1;           /* PlayStation: our symbols */
        else if (game >= 0) icon = -1;   /* Xbox face buttons: the game's own letters */
        if (game == b) game = -1;    /* already that picture */
        m->game[b] = (signed char)game, m->icon[b] = (signed char)icon;
        if (b <= PB_Y && game >= 0) m->letter[b] = (uint16_t)"ABXY"[game];
        if (b <= PB_Y && ps) m->letter[b] = ps_char(icon);   /* [UIT 0459] the faded buttons too */
        changed += game >= 0 || icon >= 0;
    }
    /* [UIT 0459] the d-pad: a cross on Xbox and PlayStation pads (four separate buttons on a Joy-Con), when each
       direction is still on its own d-pad direction */
    int dpad = 1;
    for (int k = 0; k < 4; k++) {
        char tok[32];
        first_input(get, kDpadKeys[k], kDpadDefs[k], tok, sizeof tok);
        dpad &= !uit_stricmp(tok, kDpadDefs[k]);
    }
    for (int b = PB_DPAD; dpad && b < PB_COUNT; b++) m->icon[b] = (signed char)(PI_DPAD + (b - PB_DPAD)), changed++;
    return changed;
}

static int is_font_path(const char *path) {
    size_t n = path ? strlen(path) : 0;
    return n > 20 && !strncmp(path, "Font/Font", 9) && !strcmp(path + n - 20, ".Nin_NX_NVN.bfarc.zs") && !strchr(path + 5, '/');
}
int prompts_is_font_archive(const char *path) { return is_font_path(path); }
int prompts_wants(const char *path) {
    if (!path) return 0;
    size_t n = strlen(path);
    if (prompt_live_on() && (is_font_path(path) || (!strncmp(path, "Mals/", 5) && n > 8 && !strcmp(path + n - 8, ".sarc.zs") && !strchr(path + 5, '/')) ||
                             (!strncmp(path, "UI/LayoutArchive/", 17) && n > 9 && !strcmp(path + n - 9, ".blarc.zs") && !strchr(path + 17, '/')))) return 1;   /* [UIT 0595] */
    if (is_font_path(path)) return uit_prompts_style() != UIT_PROMPTS_SWITCH;
    /* [UIT 0459] every style: the one-letter panes' messages (Xbox letters, PlayStation shapes) */
    if (!strncmp(path, "Mals/", 5) && n > 8 && !strcmp(path + n - 8, ".sarc.zs") && !strchr(path + 5, '/'))
        return uit_prompts_style() != UIT_PROMPTS_SWITCH;
    /* [UIT 0460] the other layout archives, for button images of their own */
    if (!strncmp(path, "UI/LayoutArchive/", 17) && n > 9 && !strcmp(path + n - 9, ".blarc.zs") && !strchr(path + 17, '/'))
        return uit_prompts_style() != UIT_PROMPTS_SWITCH;
    return 0;
}
int prompts_fonts_may_grow(void) {
    if (prompt_live_on()) return 1;   /* [UIT 0595] */
    const char *v = getenv("TOTK_BUTTON_PROMPTS");
    if (v && !uit_stricmp(v, "switch")) return 0;
    return !v || !*v || !strcmp(v, "-") || !uit_stricmp(v, "auto") || parse_style(v) > UIT_PROMPTS_SWITCH;
}
static size_t (*room_fn)(const char *);
void prompts_set_font_room(size_t (*room)(const char *path)) { room_fn = room; }
size_t prompts_font_room(const char *path) { return room_fn ? room_fn(path) : 0; }

/* ======================================== icon outlines ======================================== */
#define ICON_CY 302.5
typedef struct { double a, b, c, d; } Xf;   /* x' = x * a + b, y' = y * c + d */
static void icon_bounds(int icon, double *x0, double *y0, double *x1, double *y1) {
    const int16_t *o = kPromptIcons[icon].ops;
    *x0 = *y0 = 1e9, *x1 = *y1 = -1e9;
    for (size_t i = 0; o[i];) {
        int op = o[i++], np = op == 1 || op == 2 ? 1 : op == 3 ? 3 : 0;
        for (int k = 0; k < np; k++, i += 2) {
            if (o[i] < *x0) *x0 = o[i];
            if (o[i] > *x1) *x1 = o[i];
            if (o[i + 1] < *y0) *y0 = o[i + 1];
            if (o[i + 1] > *y1) *y1 = o[i + 1];
        }
    }
}

/* ---- Type 2 charstrings ---- */
typedef struct { int32_t v; uint8_t op, esc, size; } Tok;   /* op 0: a number of v (size: its encoded bytes) */
typedef struct { Tok *t; size_t n, cap; } Toks;
static int tk_push(Toks *s, int32_t v, uint8_t op) {
    if (s->n == s->cap) {
        Tok *g = realloc(s->t, (s->cap = s->cap ? s->cap * 2 : 256) * sizeof *g);
        if (!g) return -1;
        s->t = g;
    }
    uint8_t size = 0;
    if (!op) size = v >= -107 && v <= 107 ? 1 : (v >= -1131 && v <= 1131) ? 2 : 3;
    s->t[s->n++] = (Tok){v, op, 0, size};
    return 0;
}
static size_t tk_encode(const Toks *s, uint8_t *out, size_t cap) {
    size_t at = 0;
    for (size_t i = 0; i < s->n; i++) {
        const Tok *t = &s->t[i];
        if (at + 3 > cap) return 0;
        if (t->op) { out[at++] = t->op; continue; }
        int32_t v = t->v;
        if (t->size == 1) out[at++] = (uint8_t)(v + 139);
        else if (t->size == 2 && v > 0) out[at++] = (uint8_t)(247 + ((v - 108) >> 8)), out[at++] = (uint8_t)((v - 108) & 255);
        else if (t->size == 2) out[at++] = (uint8_t)(251 + ((-v - 108) >> 8)), out[at++] = (uint8_t)((-v - 108) & 255);
        else out[at++] = 28, out[at++] = (uint8_t)((uint16_t)v >> 8), out[at++] = (uint8_t)v;
    }
    return at;
}
enum { T2_RMOVETO = 21, T2_RLINETO = 5, T2_HLINETO = 6, T2_VLINETO = 7, T2_RRCURVETO = 8, T2_ENDCHAR = 14,
       T2_VHCURVETO = 30, T2_HVCURVETO = 31, T2_HHCURVETO = 27, T2_VVCURVETO = 26 };
/* the outline o through xf as Type 2 tokens (width first); xmin: the outline's least x */
static int tk_ops(Toks *s, const int16_t *o, const Xf *xf, int width, int *first_, int at[2], int *xmin) {
    int cx = at[0], cy = at[1], first = *first_, mn = *xmin;
    for (size_t i = 0; o[i];) {
        int op = o[i++];
        if (op == 4) continue;   /* contours close by themselves */
        int np = op == 3 ? 3 : 1, px[3], py[3];
        for (int k = 0; k < np; k++, i += 2) {
            px[k] = (int)lround(o[i] * xf->a + xf->b), py[k] = (int)lround(o[i + 1] * xf->c + xf->d);
            if (px[k] < mn) mn = px[k];
        }
        int r = 0;
        if (op == 1) {
            if (first) r |= tk_push(s, width, 0), first = 0;
            r |= tk_push(s, px[0] - cx, 0) | tk_push(s, py[0] - cy, 0) | tk_push(s, 0, T2_RMOVETO);
        } else if (op == 2) {
            int dx = px[0] - cx, dy = py[0] - cy;
            if (!dx && !dy) continue;
            if (!dy) r |= tk_push(s, dx, 0) | tk_push(s, 0, T2_HLINETO);
            else if (!dx) r |= tk_push(s, dy, 0) | tk_push(s, 0, T2_VLINETO);
            else r |= tk_push(s, dx, 0) | tk_push(s, dy, 0) | tk_push(s, 0, T2_RLINETO);
        } else {
            int a = px[0] - cx, b = py[0] - cy, c = px[1] - px[0], d = py[1] - py[0], e = px[2] - px[1], f = py[2] - py[1];
            if (!b && !e) r |= tk_push(s, a, 0) | tk_push(s, c, 0) | tk_push(s, d, 0) | tk_push(s, f, 0) | tk_push(s, 0, T2_HVCURVETO);
            else if (!a && !f) r |= tk_push(s, b, 0) | tk_push(s, c, 0) | tk_push(s, d, 0) | tk_push(s, e, 0) | tk_push(s, 0, T2_VHCURVETO);
            else if (!b && !f) r |= tk_push(s, a, 0) | tk_push(s, c, 0) | tk_push(s, d, 0) | tk_push(s, e, 0) | tk_push(s, 0, T2_HHCURVETO);
            else if (!a && !e) r |= tk_push(s, b, 0) | tk_push(s, c, 0) | tk_push(s, d, 0) | tk_push(s, f, 0) | tk_push(s, 0, T2_VVCURVETO);
            else r |= tk_push(s, a, 0) | tk_push(s, b, 0) | tk_push(s, c, 0) | tk_push(s, d, 0) | tk_push(s, e, 0) | tk_push(s, f, 0) |
                      tk_push(s, 0, T2_RRCURVETO);
        }
        if (r) return -1;
        cx = px[np - 1], cy = py[np - 1];
    }
    if (first) return -1;
    *xmin = mn, *first_ = first, at[0] = cx, at[1] = cy;
    return 0;
}
/* [UIT 0595] full: also two specks too small to see, at corners of the square the game's round buttons fill, so that a
   lower icon (LB, L1 ...) gets that much room in the game's font texture: a key has to fit there too (prompt_live.c) */
static int full_size;
void prompts_full_size(int on) { full_size = on; }
static int tk_outline(Toks *s, int icon, const Xf *xf, int width, int advance, int *xmin) {
    int first = 1, at[2] = {0, 0};
    *xmin = 1 << 30;
    int r = tk_ops(s, kPromptIcons[icon].ops, xf, width, &first, at, xmin);
    if (r || !full_size) return r;
    int l = advance / 2 - 283 > 20 ? advance / 2 - 283 : 20, m = advance - l;
    const int16_t dots[] = {1, (int16_t)l, 20, 2, (int16_t)(l + 1), 20, 2, (int16_t)l, 21, 4, 1, (int16_t)m, 585, 2, (int16_t)(m - 1), 585, 2, (int16_t)m, 584, 4, 0};
    return tk_ops(s, dots, &(Xf){1, 0, 1, 0}, width, &first, at, xmin);
}
/* exactly pad more bytes, same outline: numbers written in a longer form (1 -> 3 bytes: +2, 2 -> 3 bytes: +1) and,
   when that is not enough, moves of 0 0 before endchar (a move that draws nothing) */
static int tk_pad(Toks *s, size_t pad) {
    if (!pad) return 0;
    size_t n1 = 0, n2 = 0;
    for (size_t i = 0; i < s->n; i++) if (!s->t[i].op) n1 += s->t[i].size == 1, n2 += s->t[i].size == 2;
    for (size_t k = 0; k * 3 <= pad; k++) {
        size_t rest = pad - k * 3, m1 = n1 + 2 * k;   /* each move brings two one-byte zeros */
        size_t a = rest / 2 < m1 ? rest / 2 : m1, b = rest - 2 * a;
        if (b > n2) continue;
        for (size_t j = 0; j < k; j++)
            if (tk_push(s, 0, 0) || tk_push(s, 0, 0) || tk_push(s, 0, T2_RMOVETO)) return -1;
        for (size_t i = 0; i < s->n && (a || b); i++) {
            Tok *t = &s->t[i];
            if (t->op) continue;
            if (t->size == 1 && a) t->size = 3, a--;
            else if (t->size == 2 && b) t->size = 3, b--;
        }
        return a || b ? -1 : 0;
    }
    return -1;
}
static int cs_build(int icon, int advance, int nominal, size_t pad, uint8_t *out, size_t cap, size_t *len, int *xmin) {
    double x0, y0, x1, y1;
    icon_bounds(icon, &x0, &y0, &x1, &y1);
    double w = x1 - x0, room = advance - 40.0, k = w > room && room > 0 ? room / w : 1.0;
    Xf xf = {k, advance / 2.0 - (x0 + x1) / 2.0 * k, k, ICON_CY - ICON_CY * k};
    Toks s = {0};
    int ok = !tk_outline(&s, icon, &xf, advance - nominal, advance, xmin);
    if (ok) ok = !tk_pad(&s, pad) && !tk_push(&s, 0, T2_ENDCHAR);   /* the padding moves, then endchar */
    size_t n = ok ? tk_encode(&s, out, cap) : 0;
    free(s.t);
    *len = n;
    return n ? 0 : -1;
}
size_t prompts_charstring(int icon, int advance, int nominal_width, uint8_t *out, size_t cap, int *xmin) {
    size_t n = 0;
    if (icon < 0 || icon >= PI_COUNT || cs_build(icon, advance, nominal_width, 0, out, cap, &n, xmin)) return 0;
    return n;
}

/* ---- rasterizing (the HUD's button images) ---- */
typedef struct { float x0, y0, x1, y1; } Edge;
void prompts_raster(int icon, int size, int margin, uint8_t *out) {
    memset(out, 0, (size_t)size * size);
    if (icon < 0 || icon >= PI_COUNT || size <= 2 * margin) return;
    double x0, y0, x1, y1;
    icon_bounds(icon, &x0, &y0, &x1, &y1);
    double inner = size - 2.0 * margin, bw = x1 - x0, bh = y1 - y0, k = inner / (bw > bh ? bw : bh);
    double ox = margin + (inner - bw * k) / 2 - x0 * k, oy = margin + (inner - bh * k) / 2 - y0 * k;
    size_t cap = 4096, ne = 0;
    Edge *e = malloc(cap * sizeof *e);
    if (!e) return;
    const int16_t *o = kPromptIcons[icon].ops;
    double cx = 0, cy = 0, sx = 0, sy = 0;
#define PX(X) ((X) * k + ox)
#define PY(Y) (size - ((Y) * k + oy))
#define EDGE(AX, AY, BX, BY) do { if (ne == cap) { Edge *g = realloc(e, (cap *= 2) * sizeof *e); if (!g) { free(e); return; } e = g; } \
        e[ne++] = (Edge){(float)(AX), (float)(AY), (float)(BX), (float)(BY)}; } while (0)
    for (size_t i = 0;;) {
        int op = o[i++];
        if (op == 1 || op == 4 || op == 0) {
            if (cx != sx || cy != sy) EDGE(cx, cy, sx, sy);   /* close the contour */
            if (!op) break;
            if (op == 1) cx = sx = PX(o[i]), cy = sy = PY(o[i + 1]), i += 2;
            else cx = sx, cy = sy;
        } else if (op == 2) {
            double nx = PX(o[i]), ny = PY(o[i + 1]);
            i += 2;
            EDGE(cx, cy, nx, ny);
            cx = nx, cy = ny;
        } else {
            double ax = PX(o[i]), ay = PY(o[i + 1]), bx = PX(o[i + 2]), by = PY(o[i + 3]), qx = PX(o[i + 4]), qy = PY(o[i + 5]);
            i += 6;
            double px = cx, py = cy;
            for (int t = 1; t <= 16; t++) {
                double u = t / 16.0, v = 1 - u;
                double nx = v * v * v * cx + 3 * v * v * u * ax + 3 * v * u * u * bx + u * u * u * qx;
                double ny = v * v * v * cy + 3 * v * v * u * ay + 3 * v * u * u * by + u * u * u * qy;
                EDGE(px, py, nx, ny);
                px = nx, py = ny;
            }
            cx = qx, cy = qy;
        }
    }
#undef PX
#undef PY
#undef EDGE
    enum { SS = 4 };
    int n = size * SS;
    uint32_t *cover = calloc((size_t)size * size, sizeof *cover);
    float *xs = malloc(ne * sizeof *xs);
    int *ds = malloc(ne * sizeof *ds);
    for (int row = 0; cover && xs && ds && row < n; row++) {
        float y = (row + 0.5f) / SS;
        int m = 0;
        for (size_t j = 0; j < ne; j++) {
            float ay = e[j].y0, by = e[j].y1;
            if (ay == by || y < (ay < by ? ay : by) || y >= (ay < by ? by : ay)) continue;
            float x = e[j].x0 + (y - ay) * (e[j].x1 - e[j].x0) / (by - ay);
            int d = by > ay ? 1 : -1, at = m++;
            while (at > 0 && xs[at - 1] > x) xs[at] = xs[at - 1], ds[at] = ds[at - 1], at--;
            xs[at] = x, ds[at] = d;
        }
        int wind = 0;
        float start = 0;
        for (int j = 0; j < m; j++) {
            if (!wind) start = xs[j];
            wind += ds[j];
            if (!wind) {
                int c0 = (int)lroundf(start * SS), c1 = (int)lroundf(xs[j] * SS);
                if (c0 < 0) c0 = 0;
                if (c1 > n) c1 = n;
                for (int c = c0; c < c1; c++) cover[(row / SS) * size + c / SS]++;
            }
        }
    }
    for (int i = 0; cover && i < size * size; i++) out[i] = (uint8_t)(cover[i] * 255 / (SS * SS) > 255 ? 255 : cover[i] * 255 / (SS * SS));
    free(cover), free(xs), free(ds), free(e);
}

/* ======================================== OpenType CFF: the button font ======================================== */
int prompts_bfotf_xor(uint8_t *b, size_t n) {
    if (n < 16) return 0;
    uint8_t size[4], key[4];
    wbe32(size, (uint32_t)(n - 8));
    for (int i = 0; i < 4; i++) key[i] = b[4 + i] ^ size[i];
    for (size_t i = 8; i < n; i++) b[i] ^= key[(i - 8) & 3];
    return 1;
}

typedef struct { size_t base; unsigned count, offsize; size_t end; } CffIndex;   /* base: the byte before the data */
static int cff_index(const uint8_t *d, size_t n, size_t at, CffIndex *ix) {
    if (at + 2 > n) return -1;
    ix->count = be16(d + at);
    if (!ix->count) { ix->offsize = 0, ix->base = at + 2, ix->end = at + 2; return 0; }
    if (at + 3 > n) return -1;
    ix->offsize = d[at + 2];
    if (ix->offsize < 1 || ix->offsize > 4 || at + 3 + (size_t)(ix->count + 1) * ix->offsize > n) return -1;
    ix->base = at + 3 + (size_t)(ix->count + 1) * ix->offsize - 1;
    ix->end = 0;
    size_t prev = 0;
    for (unsigned i = 0; i <= ix->count; i++) {   /* offsets start at 1 and never go down */
        size_t o = 0;
        for (unsigned k = 0; k < ix->offsize; k++) o = o << 8 | d[at + 3 + (size_t)i * ix->offsize + k];
        if (o < 1 || o < prev || ix->base + o > n) return -1;
        prev = o;
    }
    ix->end = ix->base + prev;
    return 0;
}
static size_t cff_off(const uint8_t *d, const CffIndex *ix, unsigned i) {
    size_t at = ix->base + 1 - (size_t)(ix->count + 1) * ix->offsize + (size_t)i * ix->offsize, o = 0;
    for (unsigned k = 0; k < ix->offsize; k++) o = o << 8 | d[at + k];
    return ix->base + o;
}
static void cff_set_off(uint8_t *d, const CffIndex *ix, unsigned i, size_t abs) {
    size_t at = ix->base + 1 - (size_t)(ix->count + 1) * ix->offsize + (size_t)i * ix->offsize, o = abs - ix->base;
    for (unsigned k = ix->offsize; k-- > 0;) d[at + k] = (uint8_t)o, o >>= 8;
}
/* a DICT: calls f(op, operands, count) for each operator (12 x as 1200 + x); reals become their integer part */
typedef int (*DictFn)(void *ctx, int op, const double *v, int nv);
static int cff_dict(const uint8_t *d, size_t lo, size_t hi, DictFn f, void *ctx) {
    double v[48];
    int nv = 0;
    for (size_t i = lo; i < hi;) {
        uint8_t b = d[i];
        double x;
        if (b <= 21) {
            int op = b;
            i++;
            if (b == 12) { if (i >= hi) return -1; op = 1200 + d[i++]; }
            if (f(ctx, op, v, nv)) return 1;
            nv = 0;
            continue;
        }
        if (b == 28) { if (i + 3 > hi) return -1; x = (int16_t)be16(d + i + 1), i += 3; }
        else if (b == 29) { if (i + 5 > hi) return -1; x = (int32_t)be32(d + i + 1), i += 5; }
        else if (b == 30) {   /* real: nibbles to 0xf */
            char s[64];
            size_t k = 0;
            int done = 0;
            for (i++; i < hi && !done; i++)
                for (int h = 0; h < 2 && !done; h++) {
                    int nib = h ? d[i] & 15 : d[i] >> 4;
                    const char *map[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ".", "E", "E-", "", "-", ""};
                    if (nib == 15) { done = 1; break; }
                    for (const char *p = map[nib]; *p && k + 1 < sizeof s; p++) s[k++] = *p;
                }
            s[k] = 0;
            x = atof(s);
        } else if (b >= 32 && b <= 246) x = b - 139, i++;
        else if (b >= 247 && b <= 250) { if (i + 2 > hi) return -1; x = (b - 247) * 256 + d[i + 1] + 108, i += 2; }
        else if (b >= 251 && b <= 254) { if (i + 2 > hi) return -1; x = -(b - 251) * 256 - d[i + 1] - 108, i += 2; }
        else return -1;
        if (nv < 48) v[nv++] = x;
    }
    return 0;
}
typedef struct { long charstrings, priv_size, priv_off; int cid, type; } TopDict;
static int top_fn(void *ctx, int op, const double *v, int nv) {
    TopDict *t = ctx;
    if (op == 17 && nv >= 1) t->charstrings = (long)v[nv - 1];
    else if (op == 18 && nv >= 2) t->priv_size = (long)v[nv - 2], t->priv_off = (long)v[nv - 1];
    else if (op == 1230) t->cid = 1;
    else if (op == 1206 && nv >= 1) t->type = (int)v[nv - 1];
    return 0;
}
typedef struct { size_t at, len; } Table;
static int sfnt_table(const uint8_t *f, size_t n, const char *tag, Table *t, size_t *rec) {
    unsigned nt = be16(f + 4);
    if (12 + (size_t)nt * 16 > n) return -1;
    for (unsigned i = 0; i < nt; i++) {
        const uint8_t *r = f + 12 + (size_t)i * 16;
        if (memcmp(r, tag, 4)) continue;
        t->at = be32(r + 8), t->len = be32(r + 12);
        if (t->at > n || t->len > n - t->at) return -1;
        if (rec) *rec = 12 + (size_t)i * 16;
        return 0;
    }
    return -1;
}
static uint32_t sfnt_sum(const uint8_t *p, size_t len) {
    uint32_t s = 0;
    for (size_t i = 0; i < len; i += 4) {
        uint8_t w[4] = {0, 0, 0, 0};
        for (size_t k = 0; k < 4 && i + k < len; k++) w[k] = p[i + k];
        s += be32(w);
    }
    return s;
}
/* the glyph of code point cp (cmap format 4 or 12 of a Unicode subtable), 0 when none */
static unsigned cmap_glyph(const uint8_t *f, const Table *t, uint32_t cp) {
    const uint8_t *c = f + t->at;
    if (t->len < 4) return 0;
    unsigned nsub = be16(c + 2);
    unsigned best = 0;
    for (unsigned pass = 0; pass < 2 && !best; pass++)
        for (unsigned i = 0; i < nsub && !best; i++) {
            if (4 + (size_t)i * 8 + 8 > t->len) return 0;
            unsigned pid = be16(c + 4 + i * 8), eid = be16(c + 6 + i * 8);
            size_t off = be32(c + 8 + i * 8);
            if (!(pid == 0 || (pid == 3 && (eid == 1 || eid == 10)))) continue;
            if (off + 8 > t->len) continue;
            const uint8_t *s = c + off;
            unsigned fmt = be16(s);
            if (fmt == 12 && pass == 0) {
                uint32_t ng = be32(s + 12);
                if (off + 16 + (size_t)ng * 12 > t->len) continue;
                for (uint32_t g = 0; g < ng; g++) {
                    uint32_t a = be32(s + 16 + g * 12), b = be32(s + 20 + g * 12), id = be32(s + 24 + g * 12);
                    if (cp >= a && cp <= b) { best = id + (cp - a); break; }
                }
            } else if (fmt == 4 && pass == 1 && cp <= 0xffff) {
                unsigned segx2 = be16(s + 6);
                size_t len = be16(s + 2);
                if (off + len > t->len || 16 + (size_t)segx2 * 4 > len) continue;
                const uint8_t *ends = s + 14, *starts = ends + segx2 + 2, *deltas = starts + segx2, *ranges = deltas + segx2;
                for (unsigned g = 0; g < segx2 / 2; g++) {
                    unsigned e = be16(ends + g * 2), st = be16(starts + g * 2);
                    if (cp > e) continue;
                    if (cp < st) break;
                    unsigned ro = be16(ranges + g * 2), d = be16(deltas + g * 2), gid;
                    if (!ro) gid = (cp + d) & 0xffff;
                    else {
                        size_t at = (size_t)(ranges + g * 2 - s) + ro + (cp - st) * 2;
                        if (at + 2 > len) break;
                        gid = be16(s + at);
                        if (gid) gid = (gid + d) & 0xffff;
                    }
                    best = gid;
                    break;
                }
            }
        }
    return best;
}

static const uint32_t kCodepoints[PB_COUNT] = {0xE040, 0xE041, 0xE042, 0xE043, 0xE044, 0xE045, 0xE046, 0xE047, 0xE04B, 0xE04C,
                                               0xE049, 0xE060, 0xE061, 0xE062, 0xE063, 0xE064, 0xE065};
/* in place, the order glyphs are taken in when the room runs short: the face buttons together first, then these */
static const int kOrder[] = {PB_ZL, PB_ZR, PB_L, PB_R, PB_PLUS, PB_MINUS, PB_DPAD, PB_DUP, PB_DDOWN, PB_DLEFT, PB_DRIGHT,
                             PB_DUPDOWN, PB_DLEFTRIGHT};

typedef struct {
    int on;             /* will change (-1: a candidate) */
    unsigned gid, src;  /* the glyph; src: the glyph copied (game pictures) */
    int icon;           /* or our icon */
    int advance, lsb;
    size_t olen;        /* its charstring now */
    uint8_t *nb;        /* the new one */
    size_t nlen;
} GlyphJob;

typedef struct {
    uint8_t *f;
    size_t n;
    Table cff, hmtx, hhea, cmap, head, maxp;
    size_t cff_rec, hmtx_rec, head_rec;
    unsigned nglyphs, nhm;
    CffIndex names, tops, cs;
    TopDict td;
    long nominal, subrs;   /* subrs: the Private DICT's Subrs offset (from the Private DICT), 0: none */
} Otf;
static int priv_all_fn(void *ctx, int op, const double *v, int nv) {
    long *p = ctx;
    if (op == 21 && nv >= 1) p[0] = lround(v[nv - 1]);
    else if (op == 19 && nv >= 1) p[1] = lround(v[nv - 1]);
    return 0;
}
static int otf_open(uint8_t *f, size_t n, Otf *o) {
    memset(o, 0, sizeof *o);
    o->f = f, o->n = n;
    if (n < 12 || memcmp(f, "OTTO", 4)) { LOG("button font: not an OpenType CFF font"); return -1; }
    if (sfnt_table(f, n, "CFF ", &o->cff, &o->cff_rec) || sfnt_table(f, n, "hmtx", &o->hmtx, &o->hmtx_rec) || sfnt_table(f, n, "hhea", &o->hhea, NULL) ||
        sfnt_table(f, n, "cmap", &o->cmap, NULL) || sfnt_table(f, n, "head", &o->head, &o->head_rec) || sfnt_table(f, n, "maxp", &o->maxp, NULL) ||
        o->hhea.len < 36 || o->head.len < 54 || o->maxp.len < 6) { LOG("button font: a table is missing"); return -2; }
    if (be16(f + o->head.at + 18) != 1000) { LOG("button font: %u units to the em, not 1000", be16(f + o->head.at + 18)); return -3; }
    o->nglyphs = be16(f + o->maxp.at + 4), o->nhm = be16(f + o->hhea.at + 34);
    if (!o->nhm || o->hmtx.len < (size_t)o->nhm * 4 + (size_t)(o->nglyphs > o->nhm ? o->nglyphs - o->nhm : 0) * 2) { LOG("button font: short hmtx"); return -4; }
    const uint8_t *c = f + o->cff.at;
    size_t cn = o->cff.len;
    if (cn < 4 || c[0] != 1) { LOG("button font: CFF version %u", cn ? c[0] : 0); return -5; }
    if (cff_index(c, cn, c[2], &o->names) || cff_index(c, cn, o->names.end, &o->tops) || o->tops.count < 1) return -6;
    o->td = (TopDict){0, 0, 0, 0, 2};
    if (cff_dict(c, cff_off(c, &o->tops, 0), cff_off(c, &o->tops, 1), top_fn, &o->td) < 0) return -7;
    if (o->td.cid || o->td.type != 2 || o->td.charstrings <= 0) { LOG("button font: a CID-keyed or Type %d CFF", o->td.type); return -8; }
    long pv[2] = {0, 0};
    if (o->td.priv_size > 0 && (o->td.priv_off <= 0 || (size_t)o->td.priv_off + (size_t)o->td.priv_size > cn)) return -9;
    if (o->td.priv_size > 0 && cff_dict(c, (size_t)o->td.priv_off, (size_t)(o->td.priv_off + o->td.priv_size), priv_all_fn, pv) < 0) return -9;
    o->nominal = pv[0], o->subrs = pv[1];
    if (cff_index(c, cn, (size_t)o->td.charstrings, &o->cs) || o->cs.count != o->nglyphs) { LOG("button font: unexpected CharStrings"); return -10; }
    return 0;
}
static int glyph_lsb(const Otf *o, unsigned g) {
    const uint8_t *h = o->f + o->hmtx.at;
    return g < o->nhm ? (int16_t)be16(h + g * 4 + 2) : (int16_t)be16(h + o->nhm * 4 + (g - o->nhm) * 2);
}
static int glyph_adv(const Otf *o, unsigned g) { return be16(o->f + o->hmtx.at + (g < o->nhm ? g : o->nhm - 1) * 4); }
static void hmtx_put(uint8_t *f, const Otf *o, const GlyphJob *j) {
    uint8_t *h = f + o->hmtx.at;
    if (j->gid < o->nhm) wbe16(h + j->gid * 4, (unsigned)j->advance), wbe16(h + j->gid * 4 + 2, (unsigned)(j->lsb & 0xffff));
    else wbe16(h + o->nhm * 4 + (j->gid - o->nhm) * 2, (unsigned)(j->lsb & 0xffff));   /* the advance is the last full one's */
}
/* the glyphs map asks for: candidates (on = -1) with their new charstrings; returns how many were asked for */
static int otf_jobs(const Otf *o, const PromptMap *map, GlyphJob *job, int *missing) {
    const uint8_t *cc = o->f + o->cff.at;
    unsigned gids[PB_COUNT];
    for (int b = 0; b < PB_COUNT; b++) gids[b] = cmap_glyph(o->f, &o->cmap, kCodepoints[b]);
    int wanted = 0;
    *missing = 0;
    for (int b = 0; b < PB_COUNT; b++) {
        if (map->game[b] < 0 && map->icon[b] < 0) continue;
        wanted++;
        unsigned g = gids[b];
        if (!g || g >= o->nglyphs || (map->game[b] >= 0 && (!gids[(int)map->game[b]] || gids[(int)map->game[b]] >= o->nglyphs))) { (*missing)++; continue; }
        for (int k = 0; k < b; k++) if (job[k].on && job[k].gid == g) g = 0;   /* two code points on one glyph */
        if (!g) { (*missing)++; continue; }
        GlyphJob *j = &job[b];
        j->gid = g, j->icon = map->icon[b], j->src = map->game[b] >= 0 ? gids[(int)map->game[b]] : 0;
        j->olen = cff_off(cc, &o->cs, g + 1) - cff_off(cc, &o->cs, g);
        j->advance = glyph_adv(o, g), j->lsb = glyph_lsb(o, g);
        if (j->icon >= 0) {
            size_t len = 0;
            int xmin = 0;
            j->nb = malloc(4096);
            if (!j->nb || cs_build(j->icon, j->advance, (int)o->nominal, 0, j->nb, 4096, &len, &xmin)) { free(j->nb), j->nb = NULL; (*missing)++; continue; }
            j->nlen = len, j->lsb = xmin;
        } else {
            size_t so = cff_off(cc, &o->cs, j->src), se = cff_off(cc, &o->cs, j->src + 1);
            j->nb = malloc(se - so + 1);
            if (!j->nb) { (*missing)++; continue; }
            memcpy(j->nb, cc + so, se - so), j->nlen = se - so;
            j->advance = glyph_adv(o, j->src), j->lsb = glyph_lsb(o, j->src);
        }
        j->on = -1;
    }
    return wanted;
}
/* in place: which candidates fit (the face buttons as one, then one by one while the room lasts); job[].on 1 or 0.
   Returns how many fit, -1 when they do not add up (nothing to pad with); loud: say what stays */
static int inplace_choose(GlyphJob *job, int loud, long *budget_out, long *need_out) {
    long budget = 0, need = 0;
    int gen = 0, faces = 0, faces_ok = 1;
    for (int b = PB_A; b <= PB_Y; b++) if (job[b].on) { faces++; budget += (long)job[b].olen, need += (long)job[b].nlen, gen += job[b].icon >= 0; }
    if (faces && (need > budget || (need < budget && !gen))) {
        faces_ok = 0;
        if (loud) LOG("button font: the face buttons' new glyphs need %ld bytes where %ld are free: they stay as they are", need, budget);
        budget = need = gen = 0;
    }
    for (int b = PB_A; b <= PB_Y; b++) if (job[b].on) job[b].on = faces_ok;
    for (size_t i = 0; i < sizeof kOrder / sizeof *kOrder; i++) {
        GlyphJob *j = &job[kOrder[i]];
        if (!j->on) continue;
        long nb2 = budget + (long)j->olen, nn2 = need + (long)j->nlen;
        int g2 = gen + (j->icon >= 0);
        if (nn2 <= nb2) j->on = 1, budget = nb2, need = nn2, gen = g2;
        else { j->on = 0; if (loud) LOG("button font: no room for the new %s glyph (%zu bytes for %zu): it stays", kPbNames[kOrder[i]], j->nlen, j->olen); }
    }
    int count = 0;
    for (int b = 0; b < PB_COUNT; b++) count += job[b].on == 1;
    *budget_out = budget, *need_out = need;
    if (count && need < budget && !gen) {   /* only copies left and room over: nothing to pad with */
        if (loud) LOG("button font: the copied glyphs do not fit their room exactly: the font stays as it is");
        return -1;
    }
    return count;
}
/* in place: the chosen glyphs into the room of the ones they replace (the slack padded into the first one we draw) */
static int inplace_apply(const Otf *o, GlyphJob *job, int count, long budget, long need) {
    uint8_t *f = o->f, *cc = f + o->cff.at;
    size_t slack = (size_t)(budget - need);
    for (int b = 0; slack && b < PB_COUNT; b++) {
        GlyphJob *j = &job[b];
        if (j->on != 1 || j->icon < 0) continue;
        size_t len = 0;
        int xmin = 0;
        uint8_t *nb = malloc(j->nlen + slack + 4096);
        if (nb && !cs_build(j->icon, j->advance, (int)o->nominal, slack, nb, j->nlen + slack + 4096, &len, &xmin) && len == j->nlen + slack) {
            free(j->nb), j->nb = nb, j->nlen = len, slack = 0;
        } else free(nb);
    }
    if (slack) { LOG("button font: could not lay the glyphs out in their room: the font stays as it is"); return 0; }
    unsigned lo = o->nglyphs, hi = 0;
    for (int b = 0; b < PB_COUNT; b++) if (job[b].on == 1) { if (job[b].gid < lo) lo = job[b].gid; if (job[b].gid > hi) hi = job[b].gid; }
    size_t rlo = cff_off(cc, &o->cs, lo), rhi = cff_off(cc, &o->cs, hi + 1);
    uint8_t *region = malloc(rhi - rlo + 1);
    size_t *lens = malloc(sizeof *lens * (hi - lo + 1));
    int result = 0;
    if (region && lens) {
        size_t at = 0;
        int bad = 0;
        for (unsigned g = lo; g <= hi && !bad; g++) {
            const GlyphJob *j = NULL;
            for (int b = 0; b < PB_COUNT; b++) if (job[b].on == 1 && job[b].gid == g) j = &job[b];
            const uint8_t *src = j ? j->nb : cc + cff_off(cc, &o->cs, g);
            size_t len = j ? j->nlen : cff_off(cc, &o->cs, g + 1) - cff_off(cc, &o->cs, g);
            if (at + len > rhi - rlo) { bad = 1; break; }
            memcpy(region + at, src, len), lens[g - lo] = len, at += len;
        }
        if (!bad && at == rhi - rlo) {
            memcpy(cc + rlo, region, at);
            size_t pos = rlo;
            for (unsigned g = lo; g < hi; g++) pos += lens[g - lo], cff_set_off(cc, &o->cs, g + 1, pos);
            for (int b = 0; b < PB_COUNT; b++) if (job[b].on == 1) hmtx_put(f, o, &job[b]);
            /* table checksums and the font's checksum adjustment */
            wbe32(f + o->cff_rec + 4, sfnt_sum(f + o->cff.at, o->cff.len));
            wbe32(f + o->hmtx_rec + 4, sfnt_sum(f + o->hmtx.at, o->hmtx.len));
            wbe32(f + o->head.at + 8, 0);
            wbe32(f + o->head_rec + 4, sfnt_sum(f + o->head.at, o->head.len));
            wbe32(f + o->head.at + 8, 0xB1B0AFBAu - sfnt_sum(f, o->n));
            result = count;
        } else LOG("button font: the glyph room did not add up: the font stays as it is");
    }
    free(region), free(lens);
    return result;
}

/* ---- [UIT 0458] the font written again with room for the new glyphs ---- */
typedef struct { uint8_t *d; size_t n, cap; int bad; } Out;
static void out_put(Out *o, const void *p, size_t n) {
    if (o->bad) return;
    if (o->n + n > o->cap) {
        size_t cap = (o->n + n) * 2 + 256;
        uint8_t *g = realloc(o->d, cap);
        if (!g) { o->bad = 1; return; }
        o->d = g, o->cap = cap;
    }
    if (n) memcpy(o->d + o->n, p, n);
    o->n += n;
}
static void out_zero(Out *o, size_t n) { static const uint8_t z[16]; while (n) { size_t k = n < 16 ? n : 16; out_put(o, z, k); n -= k; } }
static void out_be(Out *o, uint32_t v, int bytes) { uint8_t b[4]; for (int i = 0; i < bytes; i++) b[i] = (uint8_t)(v >> (8 * (bytes - 1 - i))); out_put(o, b, (size_t)bytes); }
/* a CFF INDEX of count items: item i is items[i], lens[i] bytes */
static void index_put(Out *o, unsigned count, const uint8_t *const *items, const size_t *lens) {
    size_t total = 0;
    for (unsigned i = 0; i < count; i++) total += lens[i];
    int os = total + 1 <= 0xff ? 1 : total + 1 <= 0xffff ? 2 : total + 1 <= 0xffffff ? 3 : 4;
    out_be(o, count, 2);
    if (!count) return;
    out_be(o, (uint32_t)os, 1);
    size_t at = 1;
    for (unsigned i = 0; i <= count; i++) { out_be(o, (uint32_t)at, os); if (i < count) at += lens[i]; }
    for (unsigned i = 0; i < count; i++) out_put(o, items[i], lens[i]);
}
/* the size in bytes of the number that starts at d[i] (a DICT operand), 0 at an operator or a bad byte */
static size_t dict_num_len(const uint8_t *d, size_t i, size_t hi) {
    uint8_t b = d[i];
    if (b == 28) return 3;
    if (b == 29) return 5;
    if (b == 30) { size_t k = i + 1; while (k < hi && (d[k] & 15) != 15 && (d[k] >> 4) != 15) k++; return k < hi ? k + 1 - i : 0; }
    if (b >= 32 && b <= 246) return 1;
    if (b >= 247 && b <= 254) return 2;
    return 0;
}
/* the Top DICT [lo, hi) again with the offsets of charset (15), Encoding (16), CharStrings (17) and Private (18) as
   5-byte numbers through fix (predefined charsets and encodings kept); -1: a DICT this does not read */
static int topdict_put(Out *o, const uint8_t *d, size_t lo, size_t hi, long (*fix)(void *, long), void *ctx) {
    size_t ops[48];
    int nv = 0;
    for (size_t i = lo; i < hi;) {
        if (d[i] > 21) {
            size_t l = dict_num_len(d, i, hi);
            if (!l || i + l > hi) return -1;
            if (nv < 48) ops[nv++] = i;
            i += l;
            continue;
        }
        size_t opat = i;
        int op = d[i++];
        if (op == 12) { if (i >= hi) return -1; op = 1200 + d[i++]; }
        size_t first = nv ? ops[0] : opat;
        int last = op == 15 || op == 16 || op == 17 || op == 18 ? nv - 1 : -1;
        if (last >= 0) {
            size_t k = ops[last];   /* the last operand: an integer */
            uint8_t b = d[k];
            long val;
            if (b == 28) val = (int16_t)be16(d + k + 1);
            else if (b == 29) val = (int32_t)be32(d + k + 1);
            else if (b >= 32 && b <= 246) val = b - 139;
            else if (b >= 247 && b <= 250) val = (b - 247) * 256 + d[k + 1] + 108;
            else if (b >= 251 && b <= 254) val = -(b - 251) * 256 - d[k + 1] - 108;
            else return -1;
            int predefined = (op == 15 && val <= 2) || (op == 16 && val <= 1);
            if (!predefined) {
                out_put(o, d + first, k - first);   /* the operands before it (Private: the size) */
                long nvv = fix(ctx, val);
                uint8_t n5[5] = {29, (uint8_t)(nvv >> 24), (uint8_t)(nvv >> 16), (uint8_t)(nvv >> 8), (uint8_t)nvv};
                out_put(o, n5, 5);
                out_put(o, d + opat, i - opat);
                nv = 0;
                continue;
            }
        }
        out_put(o, d + first, i - first);
        nv = 0;
    }
    return nv ? -1 : 0;
}
typedef struct { long k, delta, cs_end; int bad; long topend; } Shift;
static long shift_fix(void *ctx, long v) {
    Shift *s = ctx;
    if (v < s->topend) s->bad = 1;   /* everything a Top DICT points to comes after it */
    return v + s->k + (v >= s->cs_end ? s->delta : 0);
}
/* the CFF table of o with the chosen glyphs' charstrings, laid out again; NULL when its layout is not one this rewrites */
static uint8_t *cff_rebuild(const Otf *o, const GlyphJob *job, size_t *out_n) {
    const uint8_t *c = o->f + o->cff.at;
    size_t cn = o->cff.len, cs_at = (size_t)o->td.charstrings, cs_end = o->cs.end;
    if (o->tops.count != 1) { LOG("button font: %u Top DICTs: not a layout this writes again", o->tops.count); return NULL; }
    long po = o->td.priv_size > 0 ? o->td.priv_off : 0;
    if (po && (size_t)po < cs_at && o->subrs > 0 && (size_t)(po + o->subrs) >= cs_at) {
        LOG("button font: its subroutines sit across the CharStrings: not a layout this writes again");
        return NULL;
    }
    if (po && (size_t)po >= cs_at && (size_t)po < cs_end) return NULL;
    /* the new CharStrings INDEX */
    const uint8_t **items = malloc(sizeof *items * (o->nglyphs + 1));
    size_t *lens = malloc(sizeof *lens * (o->nglyphs + 1));
    Out ncs = {0}, top = {0}, res = {0};
    uint8_t *ret = NULL;
    if (!items || !lens) goto done;
    for (unsigned g = 0; g < o->nglyphs; g++) {
        items[g] = c + cff_off(c, &o->cs, g), lens[g] = cff_off(c, &o->cs, g + 1) - cff_off(c, &o->cs, g);
        for (int b = 0; b < PB_COUNT; b++) if (job[b].on == 1 && job[b].gid == g) items[g] = job[b].nb, lens[g] = job[b].nlen;
    }
    index_put(&ncs, o->nglyphs, items, lens);
    if (ncs.bad) goto done;
    long delta = (long)ncs.n - (long)(cs_end - cs_at);
    /* the Top DICT: once to learn its new size, then with the offsets moved by it and by the CharStrings' growth */
    size_t t0 = cff_off(c, &o->tops, 0), t1 = cff_off(c, &o->tops, 1);
    Shift sh = {0, delta, (long)cs_end, 0, (long)o->tops.end};
    if (topdict_put(&top, c, t0, t1, shift_fix, &sh) || top.bad || sh.bad) { LOG("button font: a Top DICT this does not read"); goto done; }
    for (int pass = 0; pass < 2; pass++) {
        Out ti = {0};
        const uint8_t *tp = top.d;
        size_t tl = top.n;
        index_put(&ti, 1, &tp, &tl);
        sh.k = (long)ti.n - (long)(o->tops.end - o->names.end);
        free(ti.d);
        top.n = 0, sh.bad = 0;
        if (topdict_put(&top, c, t0, t1, shift_fix, &sh) || top.bad || sh.bad) goto done;
    }
    /* header and names, the Top DICT INDEX, String / Global Subrs / charset ... up to the CharStrings, the new
       CharStrings, the rest (Private DICT, its subroutines) */
    out_put(&res, c, o->names.end);
    const uint8_t *tp = top.d;
    size_t tl = top.n;
    index_put(&res, 1, &tp, &tl);
    if ((long)res.n - (long)o->tops.end != sh.k) goto done;
    out_put(&res, c + o->tops.end, cs_at - o->tops.end);
    out_put(&res, ncs.d, ncs.n);
    out_put(&res, c + cs_end, cn - cs_end);
    if (res.bad) goto done;
    ret = res.d, res.d = NULL, *out_n = res.n;
done:
    free(items), free(lens), free(ncs.d), free(top.d), free(res.d);
    return ret;
}
/* the font f with the table at directory record rec replaced by body: the tables laid out again in their order, each
   on 4 bytes, checksums and the head's adjustment computed again */
static uint8_t *sfnt_replace(const uint8_t *f, size_t n, size_t rec, const uint8_t *body, size_t blen, size_t *out_n) {
    unsigned nt = be16(f + 4);
    size_t dir = 12 + (size_t)nt * 16;
    if (dir > n || nt > 64) return NULL;
    unsigned order[64];
    for (unsigned i = 0; i < nt; i++) order[i] = i;
    for (unsigned i = 1; i < nt; i++)   /* by offset */
        for (unsigned k = i; k > 0 && be32(f + 12 + order[k - 1] * 16 + 8) > be32(f + 12 + order[k] * 16 + 8); k--) {
            unsigned t = order[k]; order[k] = order[k - 1], order[k - 1] = t;
        }
    Out o = {0};
    out_put(&o, f, dir);
    size_t head_at = 0;
    for (unsigned k = 0; k < nt; k++) {
        size_t r = 12 + (size_t)order[k] * 16, at = be32(f + r + 8), len = be32(f + r + 12);
        if (at > n || len > n - at) { free(o.d); return NULL; }
        out_zero(&o, -o.n & 3);
        size_t nat = o.n;
        const uint8_t *src = r == rec ? body : f + at;
        size_t nl = r == rec ? blen : len;
        out_put(&o, src, nl);
        if (o.bad) { free(o.d); return NULL; }
        wbe32(o.d + r + 8, (uint32_t)nat), wbe32(o.d + r + 12, (uint32_t)nl);
        if (!memcmp(f + r, "head", 4)) head_at = nat;
    }
    out_zero(&o, -o.n & 3);
    if (o.bad || !head_at) { free(o.d); return NULL; }
    wbe32(o.d + head_at + 8, 0);
    for (unsigned i = 0; i < nt; i++) {
        size_t r = 12 + (size_t)i * 16;
        wbe32(o.d + r + 4, sfnt_sum(o.d + be32(o.d + r + 8), be32(o.d + r + 12)));
    }
    wbe32(o.d + head_at + 8, 0xB1B0AFBAu - sfnt_sum(o.d, o.n));
    *out_n = o.n;
    return o.d;
}
static int otf_rebuild(const Otf *o, GlyphJob *job, uint8_t **out, size_t *on) {
    int count = 0;
    for (int b = 0; b < PB_COUNT; b++) if (job[b].on) job[b].on = 1, count++;
    if (!count) return 0;
    size_t cl = 0;
    uint8_t *cff = cff_rebuild(o, job, &cl);
    if (!cff) return -1;
    uint8_t *g = malloc(o->n);
    if (!g) { free(cff); return -1; }
    memcpy(g, o->f, o->n);
    for (int b = 0; b < PB_COUNT; b++) if (job[b].on == 1) hmtx_put(g, o, &job[b]);
    uint8_t *r = sfnt_replace(g, o->n, o->cff_rec, cff, cl, on);
    free(g), free(cff);
    if (!r) return -1;
    *out = r;
    return count;
}

int prompts_otf_grow(uint8_t *f, size_t n, const PromptMap *map, int grow, uint8_t **out, size_t *on) {
    *out = NULL, *on = 0;
    Otf o;
    int r = otf_open(f, n, &o);
    if (r) return r;
    GlyphJob job[PB_COUNT];
    memset(job, 0, sizeof job);
    int missing = 0, wanted = otf_jobs(&o, map, job, &missing), result = 0, candidates = 0;
    for (int b = 0; b < PB_COUNT; b++) candidates += job[b].on != 0;
    if (wanted && candidates) {
        long budget = 0, need = 0;
        GlyphJob save[PB_COUNT];
        memcpy(save, job, sizeof job);
        int fit = inplace_choose(job, 0, &budget, &need);
        if (fit == candidates) result = inplace_apply(&o, job, fit, budget, need);   /* all of them in place */
        else {
            int done = 0;
            if (grow) {
                memcpy(job, save, sizeof job);
                int k = otf_rebuild(&o, job, out, on);
                if (k > 0) {
                    LOG("button font: written again with room for %d new glyphs (%zu -> %zu bytes)", k, n, *on);
                    result = k, done = 1;
                } else LOG("button font: could not be written again (%d): the glyphs change where they fit", k);
            } else LOG("button font: not every new glyph fits in place and the font may not grow: the glyphs change where they fit");
            if (!done) {
                memcpy(job, save, sizeof job);
                fit = inplace_choose(job, 1, &budget, &need);
                if (fit > 0) result = inplace_apply(&o, job, fit, budget, need);
            }
        }
    }
    for (int b = 0; b < PB_COUNT; b++) free(job[b].nb);
    if (missing) LOG("button font: %d of the glyphs to change are not in the font", missing);
    return result;
}
int prompts_otf(uint8_t *f, size_t n, const PromptMap *map) {
    uint8_t *out = NULL;
    size_t on = 0;
    return prompts_otf_grow(f, n, map, 0, &out, &on);
}


/* ======================================== [UIT 0595] reading outlines from the game's fonts ======================================== */
/* The outline of code point cp of the OpenType CFF font f (also a CID-keyed one, as the text fonts are): Type 2 charstrings
   with their subroutines; hints are skipped. 1: *s is the outline and *advance its width. */
typedef struct { const uint8_t *c; size_t n; CffIndex gs, ls; int has_ls; PShape *s; double st[96], x, y; int sp, stems, open, steps; } T2;
static int t2_run(T2 *t, size_t a, size_t b, int depth) {   /* 1: endchar, 0: return, -1: bad */
    const uint8_t *c = t->c;
    #define A(i) (t->st[i])
    #define TO(dx, dy) (t->x += (dx), t->y += (dy))
    #define CURVE(a1, b1, c1, d1, e1, f1) do { double x1 = t->x + (a1), y1 = t->y + (b1), x2 = x1 + (c1), y2 = y1 + (d1); t->x = x2 + (e1), t->y = y2 + (f1); \
        ps_curve(t->s, x1, y1, x2, y2, t->x, t->y); } while (0)
    #define LINE(dx, dy) do { TO(dx, dy); ps_line(t->s, t->x, t->y); } while (0)
    while (a < b) {
        if (++t->steps > 20000) return -1;
        uint8_t v = c[a++];
        if (v >= 32 || v == 28) {
            double n;
            if (v == 28) { if (a + 2 > b) return -1; n = (int16_t)be16(c + a), a += 2; }
            else if (v <= 246) n = v - 139;
            else if (v == 255) { if (a + 4 > b) return -1; n = (int32_t)be32(c + a) / 65536.0, a += 4; }
            else { if (a + 1 > b) return -1; n = v <= 250 ? (v - 247) * 256 + c[a] + 108 : -(v - 251) * 256 - c[a] - 108; a++; }
            if (t->sp >= 96) return -1;
            t->st[t->sp++] = n;
            continue;
        }
        int n = t->sp, i = 0;
        switch (v) {
        case 1: case 3: case 18: case 23: t->stems += n / 2, t->sp = 0; break;
        case 19: case 20: t->stems += n / 2, t->sp = 0, a += (size_t)(t->stems + 7) / 8; break;
        case 21: if (n < 2) return -1; TO(A(n - 2), A(n - 1)); ps_move(t->s, t->x, t->y), t->sp = 0, t->open = 1; break;
        case 22: if (n < 1) return -1; TO(A(n - 1), 0); ps_move(t->s, t->x, t->y), t->sp = 0, t->open = 1; break;
        case 4: if (n < 1) return -1; TO(0, A(n - 1)); ps_move(t->s, t->x, t->y), t->sp = 0, t->open = 1; break;
        case 10: case 29: {
            const CffIndex *ix = v == 10 ? &t->ls : &t->gs;
            if (n < 1 || depth > 10 || (v == 10 && !t->has_ls)) return -1;
            long k = (long)A(n - 1) + (ix->count < 1240 ? 107 : ix->count < 33900 ? 1131 : 32768);
            t->sp--;
            if (k < 0 || k >= (long)ix->count) return -1;
            int r = t2_run(t, cff_off(c, ix, (unsigned)k), cff_off(c, ix, (unsigned)k + 1), depth + 1);
            if (r) return r;
            break;
        }
        case 11: return 0;
        case 14: return 1;
        default:
            if (!t->open) return -1;
            t->sp = 0;
            if (v == 5) for (; i + 2 <= n; i += 2) LINE(A(i), A(i + 1));
            else if (v == 6 || v == 7) for (int h = v == 6; i < n; i++, h = !h) { if (h) LINE(A(i), 0); else LINE(0, A(i)); }
            else if (v == 8) for (; i + 6 <= n; i += 6) CURVE(A(i), A(i + 1), A(i + 2), A(i + 3), A(i + 4), A(i + 5));
            else if (v == 24) { for (; i + 8 <= n; i += 6) CURVE(A(i), A(i + 1), A(i + 2), A(i + 3), A(i + 4), A(i + 5)); if (i + 2 <= n) LINE(A(i), A(i + 1)); }
            else if (v == 25) { for (; i + 8 <= n; i += 2) LINE(A(i), A(i + 1)); if (i + 6 <= n) CURVE(A(i), A(i + 1), A(i + 2), A(i + 3), A(i + 4), A(i + 5)); }
            else if (v == 26) { double d = 0; if (n & 1) d = A(i++); for (; i + 4 <= n; i += 4, d = 0) CURVE(d, A(i), A(i + 1), A(i + 2), 0, A(i + 3)); }
            else if (v == 27) { double d = 0; if (n & 1) d = A(i++); for (; i + 4 <= n; i += 4, d = 0) CURVE(A(i), d, A(i + 1), A(i + 2), A(i + 3), 0); }
            else if (v == 30 || v == 31)
                for (int h = v == 31; i + 4 <= n; i += 4, h = !h) {
                    double last = n - i == 5 ? A(i + 4) : 0;
                    if (h) CURVE(A(i), 0, A(i + 1), A(i + 2), last, A(i + 3)); else CURVE(0, A(i), A(i + 1), A(i + 2), A(i + 3), last);
                }
            else if (v == 12) {
                if (a >= b) return -1;
                uint8_t w = c[a++];
                if (w == 35 && n >= 12) { CURVE(A(0), A(1), A(2), A(3), A(4), A(5)); CURVE(A(6), A(7), A(8), A(9), A(10), A(11)); }
                else if (w == 34 && n >= 7) { CURVE(A(0), 0, A(1), A(2), A(3), 0); CURVE(A(4), 0, A(5), -A(2), A(6), 0); }
                else if (w == 36 && n >= 9) { CURVE(A(0), A(1), A(2), A(3), A(4), 0); CURVE(A(5), 0, A(6), A(7), A(8), -(A(1) + A(3) + A(7))); }
                else if (w == 37 && n >= 11) {
                    double dx = A(0) + A(2) + A(4) + A(6) + A(8), dy = A(1) + A(3) + A(5) + A(7) + A(9);
                    CURVE(A(0), A(1), A(2), A(3), A(4), A(5));
                    CURVE(A(6), A(7), A(8), A(9), fabs(dx) > fabs(dy) ? A(10) : -dx, fabs(dx) > fabs(dy) ? -dy : A(10));
                } else return -1;
            } else return -1;
        }
    }
    return 0;
    #undef A
    #undef TO
    #undef CURVE
    #undef LINE
}
typedef struct { TopDict t; long fda, fds; } CidDict;
static int cid_fn(void *ctx, int op, const double *v, int nv) {
    CidDict *d = ctx;
    if (op == 1236 && nv) d->fda = (long)v[nv - 1];
    if (op == 1237 && nv) d->fds = (long)v[nv - 1];
    return top_fn(&d->t, op, v, nv);
}
int prompts_outline(const uint8_t *f, size_t n, uint32_t cp, PShape *s, int *advance) {
    Table cff, cmap, hmtx, hhea, maxp;
    memset(s, 0, sizeof *s);
    if (n < 12 || memcmp(f, "OTTO", 4) || sfnt_table(f, n, "CFF ", &cff, NULL) || sfnt_table(f, n, "cmap", &cmap, NULL) || sfnt_table(f, n, "hmtx", &hmtx, NULL) ||
        sfnt_table(f, n, "hhea", &hhea, NULL) || sfnt_table(f, n, "maxp", &maxp, NULL) || hhea.len < 36 || maxp.len < 6) return 0;
    unsigned g = cmap_glyph(f, &cmap, cp), nhm = be16(f + hhea.at + 34);
    if (!g || !nhm || hmtx.len < (size_t)nhm * 4) return 0;
    T2 t = {.c = f + cff.at, .n = cff.len, .s = s};
    CffIndex names, tops, strs, cs;
    CidDict d = {{0, 0, 0, 0, 2}, 0, 0};
    if (t.n < 4 || cff_index(t.c, t.n, t.c[2], &names) || cff_index(t.c, t.n, names.end, &tops) || !tops.count || cff_index(t.c, t.n, tops.end, &strs) ||
        cff_index(t.c, t.n, strs.end, &t.gs) || cff_dict(t.c, cff_off(t.c, &tops, 0), cff_off(t.c, &tops, 1), cid_fn, &d) < 0 ||
        d.t.type != 2 || d.t.charstrings <= 0 || cff_index(t.c, t.n, (size_t)d.t.charstrings, &cs) || g >= cs.count) return 0;
    if (d.t.cid) {   /* the glyph's own font dictionary has the Private DICT */
        CffIndex fd;
        size_t q = (size_t)d.fds;
        unsigned which = 0;
        if (d.fda <= 0 || d.fds <= 0 || cff_index(t.c, t.n, (size_t)d.fda, &fd) || q + 5 > t.n) return 0;
        if (t.c[q] == 0) { if (q + 1 + g >= t.n) return 0; which = t.c[q + 1 + g]; }
        else if (t.c[q] == 3) {
            unsigned nr = be16(t.c + q + 1);
            if (q + 3 + (size_t)nr * 3 + 2 > t.n) return 0;
            for (unsigned r = 0; r < nr; r++) if (g >= be16(t.c + q + 3 + r * 3)) which = t.c[q + 5 + r * 3];
        } else return 0;
        TopDict sub = {0, 0, 0, 0, 2};
        if (which >= fd.count || cff_dict(t.c, cff_off(t.c, &fd, which), cff_off(t.c, &fd, which + 1), top_fn, &sub) < 0) return 0;
        d.t.priv_off = sub.priv_off, d.t.priv_size = sub.priv_size;
    }
    if (d.t.priv_size > 0 && d.t.priv_off > 0 && (size_t)(d.t.priv_off + d.t.priv_size) <= t.n) {
        long pv[2] = {0, 0};
        if (cff_dict(t.c, (size_t)d.t.priv_off, (size_t)(d.t.priv_off + d.t.priv_size), priv_all_fn, pv) < 0) return 0;
        t.has_ls = pv[1] > 0 && !cff_index(t.c, t.n, (size_t)(d.t.priv_off + pv[1]), &t.ls);
    }
    int r = t2_run(&t, cff_off(t.c, &cs, g), cff_off(t.c, &cs, g + 1), 0);
    if (r < 0 || s->bad || !s->n) { ps_free(s); return 0; }
    if (advance) *advance = be16(f + hmtx.at + (g < nhm ? g : nhm - 1) * 4);
    return 1;
}

/* [UIT 0458] the SARC d with the member at [mlo, mhi) replaced by body: the members laid out again in their order,
   each at an offset with at least the alignment its old one had (up to 0x2000); the header, SFAT and SFNT stay */
static uint8_t *sarc_replace(const uint8_t *d, size_t n, size_t mlo, const uint8_t *body, size_t bl, size_t *on) {
    if (n < 0x20 || memcmp(d, "SARC", 4) || d[6] != 0xff || d[7] != 0xfe) return NULL;
    size_t head = rd16(d + 4), start = rd32(d + 12);
    if (head + 12 > n || memcmp(d + head, "SFAT", 4) || start > n) return NULL;
    size_t count = rd16(d + head + 6);
    if (head + 12 + count * 16 > start || count > 65535) return NULL;
    size_t *ord = malloc(sizeof *ord * (count + 1));
    if (!ord) return NULL;
    for (size_t i = 0; i < count; i++) ord[i] = i;
    for (size_t i = 1; i < count; i++)
        for (size_t k = i; k > 0 && rd32(d + head + 12 + ord[k - 1] * 16 + 8) > rd32(d + head + 12 + ord[k] * 16 + 8); k--) {
            size_t t = ord[k]; ord[k] = ord[k - 1], ord[k - 1] = t;
        }
    Out o = {0};
    out_put(&o, d, start);
    for (size_t k = 0; k < count; k++) {
        size_t e = head + 12 + ord[k] * 16, lo = start + rd32(d + e + 8), hi = start + rd32(d + e + 12);
        if (lo > hi || hi > n) { free(o.d), free(ord); return NULL; }
        size_t align = lo ? (lo & (~lo + 1)) : 0x2000;
        if (align > 0x2000) align = 0x2000;
        out_zero(&o, (align - o.n % align) % align);
        size_t at = o.n;
        if (lo == mlo) out_put(&o, body, bl);
        else out_put(&o, d + lo, hi - lo);
        if (o.bad) { free(o.d), free(ord); return NULL; }
        uint8_t w[8];
        uint32_t a = (uint32_t)(at - start), b = (uint32_t)(o.n - start);
        for (int i = 0; i < 4; i++) w[i] = (uint8_t)(a >> (8 * i)), w[4 + i] = (uint8_t)(b >> (8 * i));
        memcpy(o.d + e + 8, w, 8);
    }
    free(ord);
    if (o.bad) { free(o.d); return NULL; }
    for (int i = 0; i < 4; i++) o.d[8 + i] = (uint8_t)(o.n >> (8 * i));
    *on = o.n;
    return o.d;
}

int prompts_font_archive_grow(uint8_t *d, size_t n, const PromptMap *map, size_t room, uint8_t **grown, size_t *grown_n) {
    *grown = NULL, *grown_n = 0;
    RomfixMember *m = NULL;
    int nm = romfix_sarc(d, n, &m), r = -1, found = 0;
    for (int i = 0; i < nm; i++) {
        if (strcmp(m[i].name, "scft/External.bfotf")) continue;
        found = 1;
        uint8_t *b = d + m[i].lo;
        size_t bn = m[i].hi - m[i].lo;
        if (!prompts_bfotf_xor(b, bn)) break;
        if (memcmp(b + 8, "OTTO", 4)) { prompts_bfotf_xor(b, bn); LOG("scft/External.bfotf: not the button font this reads"); r = -2; break; }
        uint8_t *otf = NULL;
        size_t on = 0;
        r = prompts_otf_grow(b + 8, bn - 8, map, room > 0, &otf, &on);
        if (otf) {
            /* the new .bfotf: the same first word and key, its own size */
            uint8_t *blob = malloc(on + 8);
            uint8_t sz[4], key[4];
            wbe32(sz, (uint32_t)(bn - 8));
            for (int k = 0; k < 4; k++) key[k] = b[4 + k] ^ sz[k];
            if (blob) {
                memcpy(blob, b, 4);
                wbe32(blob + 4, (uint32_t)on);
                for (int k = 0; k < 4; k++) blob[4 + k] ^= key[k];
                memcpy(blob + 8, otf, on);
                prompts_bfotf_xor(blob, on + 8);
            }
            prompts_bfotf_xor(b, bn);   /* d as it was */
            size_t an = 0;
            uint8_t *arc = blob ? sarc_replace(d, n, m[i].lo, blob, on + 8, &an) : NULL;
            free(blob), free(otf);
            if (arc && an <= n + room) {
                LOG("font archive: %zu -> %zu bytes (its size table entry has %zu more)", n, an, room);
                *grown = arc, *grown_n = an;
            } else {
                if (arc) LOG("font archive: would grow by %zu bytes, more than the %zu its size table entry has: the glyphs change where they fit", an - n, room);
                else LOG("font archive: could not be laid out again: the glyphs change where they fit");
                free(arc);
                prompts_bfotf_xor(b, bn);
                r = prompts_otf_grow(b + 8, bn - 8, map, 0, &otf, &on);
                prompts_bfotf_xor(b, bn);
            }
        } else prompts_bfotf_xor(b, bn);
        break;
    }
    if (nm < 0) LOG("font archive: not a SARC archive this reads");
    else if (!found) LOG("font archive: no scft/External.bfotf");
    free(m);
    return r;
}
int prompts_font_archive(uint8_t *d, size_t n, const PromptMap *map) {
    uint8_t *g = NULL;
    size_t gn = 0;
    return prompts_font_archive_grow(d, n, map, 0, &g, &gn);
}

/* ======================================== the Common archive: images and letters ======================================== */
uint32_t prompts_gob_offset(uint32_t x, uint32_t y, uint32_t wg, uint32_t bh) {
    return (y / (8 * bh)) * 512 * bh * wg + (x / 64) * 512 * bh + ((y % (8 * bh)) / 8) * 512 + ((x % 64) / 32) * 256 +
           ((y % 8) / 2) * 64 + ((x % 32) / 16) * 32 + (y % 2) * 16 + (x % 16);
}
/* [UIT 0460] a button image: Nt_KeyTex<button>_<n> (the part of the name before '^'); button: PB_*, or -1 for one
   this does not draw (the sticks, the d-pad pictures ...: named in the log) */
typedef struct { size_t info, data; uint32_t size, fmt, w, h, mips, bh; int button; char name[40]; unsigned variant; } Tex;
static const char *const kTexButtons[PB_BOUND + 1] = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "Plus", "Minus"};
static int ieq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}
static int tex_button(const char *s, size_t nl, unsigned *variant) {
    static const char pre[] = "Nt_KeyTex";
    if (nl < sizeof pre || memcmp(s, pre, sizeof pre - 1)) return -2;
    size_t a = sizeof pre - 1, e = a;
    while (e < nl && s[e] != '_') e++;
    if (e == a || e + 2 > nl) return -2;
    size_t k = e + 1;
    unsigned v = 0;
    if (!(s[k] >= '0' && s[k] <= '9')) return -2;
    while (k < nl && s[k] >= '0' && s[k] <= '9') v = v * 10 + (unsigned)(s[k++] - '0');
    if (k != nl) return -2;
    *variant = v;
    for (int b = 0; b <= PB_BOUND; b++)
        if (strlen(kTexButtons[b]) == e - a && ieq_n(kTexButtons[b], s + a, e - a)) return b;
    return -1;
}
/* every button image of the BNTX at [lo, hi): *out (malloc'd), the count; -1 when it is not a texture list this reads */
static int bntx_list(const uint8_t *d, size_t lo, size_t hi, Tex **out) {
    *out = NULL;
    if (hi - lo < 0x30 || memcmp(d + lo, "BNTX", 4) || memcmp(d + lo + 0x20, "NX  ", 4)) return -1;
    uint32_t count = rd32(d + lo + 0x24);
    uint64_t table = rd64(d + lo + 0x28);
    if (table > hi - lo || (uint64_t)count * 8 > hi - lo - table) return -1;
    Tex *t = calloc((size_t)count + 1, sizeof *t);
    if (!t) return -1;
    int nt = 0;
    for (uint32_t k = 0; k < count; k++) {
        uint64_t info = rd64(d + lo + table + 8ull * k);
        if (info > hi - lo || hi - lo - info < 0x78 || memcmp(d + lo + info, "BRTI", 4)) { free(t); return -1; }
        size_t ia = lo + (size_t)info;
        uint64_t name = rd64(d + ia + 0x60);
        if (name > hi - lo - 2) { free(t); return -1; }
        size_t nl = rd16(d + lo + name);
        if (name + 2 + nl > hi - lo) { free(t); return -1; }
        const char *s = (const char *)d + lo + name + 2;
        size_t base = 0;
        while (base < nl && s[base] != '^') base++;
        unsigned variant = 0;
        int b = tex_button(s, base, &variant);
        if (b == -2) continue;
        uint64_t mt = rd64(d + ia + 0x70);
        if (mt > hi - lo - 8) { free(t); return -1; }
        uint64_t m0 = rd64(d + lo + mt);
        Tex *x = &t[nt];
        x->info = ia, x->size = rd32(d + ia + 0x50), x->fmt = rd32(d + ia + 0x1c), x->mips = rd16(d + ia + 0x16);
        x->w = rd32(d + ia + 0x24), x->h = rd32(d + ia + 0x28), x->bh = 1u << (rd32(d + ia + 0x34) & 7);
        if (m0 > hi - lo || x->size > hi - lo - m0) { free(t); return -1; }
        x->data = lo + (size_t)m0, x->button = b, x->variant = variant;
        snprintf(x->name, sizeof x->name, "%.*s", (int)(base < 39 ? base : 39), s);
        nt++;
    }
    *out = t;
    return nt;
}
static int same_shape(const uint8_t *d, const Tex *a, const Tex *b) {
    return !memcmp(d + a->info + 0x10, d + b->info + 0x10, 0x2c) && a->size == b->size;
}
#define R8_UNORM 0x201u
static int tex_paint(uint8_t *d, const Tex *t, int icon) {
    if (t->fmt != R8_UNORM || t->w != t->h || t->w < 16 || t->w > 1024 || t->mips != 1) return -1;
    uint32_t wg = (t->w + 63) / 64;
    if (prompts_gob_offset(t->w - 1, t->h - 1, wg, t->bh) >= t->size) return -1;
    uint8_t *mask = malloc((size_t)t->w * t->h);
    if (!mask) return -1;
    prompts_raster(icon, (int)t->w, 4, mask);
    for (uint32_t y = 0; y < t->h; y++)
        for (uint32_t x = 0; x < t->w; x++) d[t->data + prompts_gob_offset(x, y, wg, t->bh)] = mask[y * t->w + x];
    free(mask);
    return 0;
}
/* the button images of the BNTX member bn: copied (Xbox A and B trade places) or drawn. *skipped: images that are
   not the kind this draws; others: the names of the button images this leaves alone, for the log */
static int images_apply(uint8_t *d, const RomfixMember *bn, const PromptMap *map, int *skipped, char *others, size_t ocap, int *found) {
    Tex *tex = NULL;
    int nt = bntx_list(d, bn->lo, bn->hi, &tex);
    *skipped = 0, *found = nt > 0 ? nt : 0;
    if (others && ocap) others[0] = 0;
    if (nt < 0) return -1;
    /* the game's pictures first, from a copy */
    uint8_t **save = calloc((size_t)nt + 1, sizeof *save);
    for (int i = 0; save && i < nt; i++)
        if (tex[i].button >= 0 && tex[i].button <= PB_Y && (save[i] = malloc(tex[i].size))) memcpy(save[i], d + tex[i].data, tex[i].size);
    int changed = 0;
    size_t ol = 0;
    for (int i = 0; i < nt; i++) {
        Tex *t = &tex[i];
        int b = t->button;
        if (b < 0) {
            if (others && ol + strlen(t->name) + 3 < ocap) ol += (size_t)snprintf(others + ol, ocap - ol, "%s%s", ol ? ", " : "", t->name);
            continue;
        }
        if (map->game[b] < 0 && map->icon[b] < 0) continue;
        if (map->game[b] >= 0) {
            int s = map->game[b], from = -1;
            for (int k = 0; k < nt; k++) if (tex[k].button == s && tex[k].variant == t->variant) from = k;
            if (from < 0 || !save || !save[from] || !same_shape(d, t, &tex[from])) { (*skipped)++; continue; }
            memcpy(d + t->data, save[from], t->size);
            changed++;
        } else if (!tex_paint(d, t, map->icon[b])) changed++;
        else (*skipped)++;
    }
    for (int i = 0; i < nt; i++) {   /* [UIT 0595] as the game gets them, for the keyboard's */
        const Tex *t = &tex[i];
        int st = !strncmp(t->name, "Nt_KeyTexLSt_", 13);
        if (t->fmt == R8_UNORM && t->mips == 1 && (t->button >= 0 || st)) prompt_live_image(st ? PL_LSTICK : t->button, (int)t->variant, d + t->data, t->size, (int)t->w, (int)t->h);
    }
    for (int i = 0; save && i < nt; i++) free(save[i]);
    free(save), free(tex);
    return changed;
}
/* the one-letter text panes T_{A,B,X,Y}_<n> of a layout: their letter -> map->letter */
static uint16_t letter_of(const PromptMap *map, uint16_t ch) {
    for (int b = 0; b < 4; b++) if (ch == (uint16_t)"ABXY"[b]) return map->letter[b];
    return 0;
}
static int pane_name_ok(const char *s, size_t cap) {
    if (cap < 5 || s[0] != 'T' || s[1] != '_' || !s[2] || !strchr("ABXY", s[2]) || s[3] != '_') return 0;
    size_t i = 4;
    if (!(s[i] >= '0' && s[i] <= '9')) return 0;
    while (i < cap && s[i] >= '0' && s[i] <= '9') i++;
    return i == cap || !s[i];
}
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static int bflyt_letters(uint8_t *d, size_t lo, size_t hi, const PromptMap *map, int write) {
    if (hi - lo < 0x14 || memcmp(d + lo, "FLYT", 4)) return 0;
    size_t pos = lo + rd16(d + lo + 6);
    int changed = 0;
    while (pos + 8 <= hi) {
        uint32_t size = rd32(d + pos + 4);
        if (!memcmp(d + pos, "txt1", 4) && size >= 0x68 && pos + size <= hi) {
            char name[25];
            memcpy(name, d + pos + 12, 24), name[24] = 0;
            uint16_t len = rd16(d + pos + 0x56);
            uint32_t at = rd32(d + pos + 0x64);
            if (pane_name_ok(name, 24) && len == 4 && at && pos + at + 4 <= hi && rd16(d + pos + at + 2) == 0) {
                uint16_t nl = letter_of(map, rd16(d + pos + at));
                if (nl) {
                    if (write) put16(d + pos + at, nl);
                    changed++;
                }
            }
        }
        if (!size) break;
        pos += size;
    }
    return changed;
}

int prompts_common(uint8_t *d, size_t n, const RomfixMember *m, int nm, const PromptMap *map) {
    (void)n;   /* the members are checked against it by romfix_sarc */
    const RomfixMember *bn = NULL;
    for (int i = 0; i < nm; i++) if (!strcmp(m[i].name, "timg/__Combined.bntx")) bn = &m[i];
    if (!bn) { LOG("Common archive: no timg/__Combined.bntx"); return -1; }
    int skipped = 0, found = 0;
    char others[512];
    int changed = images_apply(d, bn, map, &skipped, others, sizeof others, &found);
    if (changed < 0) { LOG("Common archive: timg/__Combined.bntx is not a texture list this reads"); return -2; }
    if (skipped) LOG("Common archive: %d button images are not the kind this draws: they stay", skipped);
    if (others[0]) LOG("Common archive: button images that are the same on every controller, left as they are: %s", others);
    int letters = 0;
    if (map->letter[0] || map->letter[1] || map->letter[2] || map->letter[3])
        for (int i = 0; i < nm; i++) {
            size_t l = strlen(m[i].name);
            if (l > 6 && !strcmp(m[i].name + l - 6, ".bflyt")) letters += bflyt_letters(d, m[i].lo, m[i].hi, map, 1);
        }
    LOG("Common archive: %d button images changed, %d letter panes", changed, letters);
    return changed + letters;
}
int prompts_layout(uint8_t *d, size_t n, const RomfixMember *m, int nm, const PromptMap *map) {
    (void)n;
    int changed = 0, skipped = 0, found = 0;
    char others[512];
    for (int i = 0; i < nm; i++) {
        size_t l = strlen(m[i].name);
        if (l < 5 || strcmp(m[i].name + l - 5, ".bntx")) continue;
        int s = 0, f = 0, r = images_apply(d, &m[i], map, &s, others, sizeof others, &f);
        if (r > 0) changed += r;
        skipped += s, found += f;
        if (others[0]) LOG("%s: button images that are the same on every controller, left as they are: %s", m[i].name, others);
    }
    if (skipped) LOG("layout archive: %d button images are not the kind this draws: they stay", skipped);
    return changed;
}

/* ======================================== Mals: the letters of the action prompt's panes ======================================== */
static int msbt_letters(uint8_t *d, size_t n, const PromptMap *map) {
    if (n < 0x20 || memcmp(d, "MsgStdBn", 8) || d[8] != 0xff || d[9] != 0xfe || d[0x0c] != 1) return -1;
    size_t lbl = 0, lbl_n = 0, txt = 0, txt_n = 0, pos = 0x20;
    for (unsigned s = 0, ns = rd16(d + 0x0e); s < ns; s++) {
        if (pos + 16 > n) return -1;
        size_t size = rd32(d + pos + 4);
        if (size > n - pos - 16) return -1;
        if (!memcmp(d + pos, "LBL1", 4)) lbl = pos + 16, lbl_n = size;
        if (!memcmp(d + pos, "TXT2", 4)) txt = pos + 16, txt_n = size;
        pos = (pos + 16 + size + 15) & ~(size_t)15;
    }
    if (!lbl || !txt || lbl_n < 4 || txt_n < 4) return -1;
    uint32_t count = rd32(d + txt);
    if ((uint64_t)count * 4 + 4 > txt_n) return -1;
    int changed = 0;
    uint32_t groups = rd32(d + lbl);
    if ((uint64_t)groups * 8 + 4 > lbl_n) return -1;
    for (uint32_t g = 0; g < groups; g++) {
        uint32_t k = rd32(d + lbl + 4 + g * 8), at = rd32(d + lbl + 8 + g * 8);
        size_t p = lbl + at;
        for (uint32_t e = 0; e < k; e++) {
            if (p + 1 > lbl + lbl_n) return -1;
            size_t l = d[p];
            if (p + 1 + l + 4 > lbl + lbl_n) return -1;
            char name[64];
            size_t cl = l < sizeof name - 1 ? l : sizeof name - 1;
            memcpy(name, d + p + 1, cl), name[cl] = 0;
            uint32_t idx = rd32(d + p + 1 + l);
            p += 1 + l + 4;
            if (!pane_name_ok(name, cl) || idx >= count) continue;
            size_t so = rd32(d + txt + 4 + idx * 4), se = idx + 1 < count ? rd32(d + txt + 4 + (idx + 1) * 4) : txt_n;
            if (so > se || se > txt_n || se - so != 4) continue;
            uint16_t nl = letter_of(map, rd16(d + txt + so));
            if (nl && rd16(d + txt + so + 2) == 0) put16(d + txt + so, nl), changed++;
        }
    }
    return changed;
}
int prompts_mals(uint8_t *d, size_t n, const PromptMap *map) {
    if (!(map->letter[0] || map->letter[1] || map->letter[2] || map->letter[3])) return 0;
    RomfixMember *m = NULL;
    int nm = romfix_sarc(d, n, &m), r = -1;
    for (int i = 0; i < nm; i++)
        if (!strcmp(m[i].name, "LayoutMsg/DoCommand_00.msbt")) r = msbt_letters(d + m[i].lo, m[i].hi - m[i].lo, map);
    free(m);
    return r;
}

/* tools/tests/test_prompts.c: an icon's charstring with exactly pad bytes more */
int prompts_test_build(int icon, int advance, int nominal, size_t pad, uint8_t *out, size_t cap, size_t *len, int *xmin);
int prompts_test_build(int icon, int advance, int nominal, size_t pad, uint8_t *out, size_t cap, size_t *len, int *xmin) {
    return icon < 0 || icon >= PI_COUNT ? -1 : cs_build(icon, advance, nominal, pad, out, cap, len, xmin);
}
