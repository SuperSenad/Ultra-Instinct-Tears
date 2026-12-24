/* [UIT 0452] Button prompts that match the controller: Game > Controller > Button prompts (TOTK_BUTTON_PROMPTS).
 *
 *   TOTK_BUTTON_PROMPTS=switch | auto | xbox | ps4 | ps5     ([UIT 0453] absent: auto; "switch": the game's own Switch
 *   buttons, nothing changed)
 *
 * The game draws its button prompts from three kinds of data, all edited in memory when the game opens the file
 * (romfix.c serves the result; no file in the game folder is written):
 *   - the button font scft/External.bfotf inside every Font/Font<region>.Nin_NX_NVN.bfarc.zs: the glyphs at U+E040.. (A B X Y,
 *     L R ZL ZR, Plus, Minus, [UIT 0459] the d-pad U+E049 and U+E060..E065) that every text prompt uses;
 *   - the button images Nt_KeyTex<button>_<n> of timg/__Combined.bntx in the Common layout archive (the action prompt
 *     "A Talk" and the button guide in the corner) and [UIT 0460] in any other layout archive that has its own;
 *   - the one-letter text panes T_{A,B,X,Y}_<n> around the action prompt (the faded buttons), in the Common archive's
 *     layouts and in LayoutMsg/DoCommand_00.msbt of the Mals/<language> archives: Xbox letters, or [UIT 0459] the
 *     PlayStation shapes (U+00D7 x, U+25CB circle, U+25A1 square, U+25B3 triangle, which the game's text font has).
 * Which picture a Switch button gets follows the controller button that presses it: the first controller input bound
 * to it (TOTK_PAD_<button>, input_map.h; by default Switch A is the right face button). So with the default bindings
 * Switch A shows Xbox B or PlayStation Circle, the button the player actually presses.
 * Xbox face buttons reuse the game's own letter glyphs and images (A B X Y are letters on both); the PlayStation
 * symbols, the shoulder and trigger names (LB RT L1 R2 ...), Menu / View / Options / Share / Create and the d-pad are
 * drawn from prompt_icons.h (our own drawings, made by tools/gen_prompt_icons.py).
 * [UIT 0458] The new glyphs are larger than the game's (which share outlines through subroutines), so the button font
 * is written again with room for them: the font, its archive member and the archive grow by a few hundred bytes, and
 * the resource size table entry of each font archive is raised to match (fs.c serves that table; it must be read
 * before the fonts, as the game does). Without that raise (a table that could not be read, or merges turned off) the
 * glyphs are changed in place only where they fit, as before. Every other edit keeps the file's size. Each one checks
 * the data first and leaves the file as it is (and says why in the log) when it is not what it expects. Auto is decided
 * once, when the game starts: the controller connected then, else the last one Auto saw
 * (userdata/button-prompts-auto.txt), else the Switch buttons. Every style uses the same edits. */
#ifndef UIT_PROMPTS_H
#define UIT_PROMPTS_H
#include <stddef.h>
#include <stdint.h>
#include "prompt_shape.h"
#include "romfix.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { UIT_PROMPTS_SWITCH, UIT_PROMPTS_XBOX, UIT_PROMPTS_PS4, UIT_PROMPTS_PS5 };

/* window_sdl.c: the family of the connected controller (UIT_PROMPTS_*), -1 when none is connected */
void uit_prompts_set_detector(int (*detect)(void));
/* the style in effect (decided once, the first time it is asked) */
int uit_prompts_style(void);
const char *uit_prompts_name(int style);

/* What each prompt shows: for the 10 Switch buttons (PB_*) either the game's own picture of another button (game >= 0:
   a PB_ index) or one of our icons (icon >= 0: a PI_ index), or neither (both -1: unchanged). */
/* [UIT 0459] PB_DPAD..: the d-pad glyphs (all four, one direction, up and down, left and right) */
enum { PB_A, PB_B, PB_X, PB_Y, PB_L, PB_R, PB_ZL, PB_ZR, PB_PLUS, PB_MINUS, PB_BOUND = PB_MINUS,
       PB_DPAD, PB_DUP, PB_DDOWN, PB_DLEFT, PB_DRIGHT, PB_DUPDOWN, PB_DLEFTRIGHT, PB_COUNT };
/* letter: what the one-letter panes of Switch A B X Y show instead (a UTF-16 code unit, 0: unchanged) */
typedef struct { signed char game[PB_COUNT], icon[PB_COUNT]; int style; uint16_t letter[4]; } PromptMap;
/* the map for a style and the current bindings (get: the cfg lookup, NULL = getenv). 0: nothing to change */
int prompts_map(int style, const char *(*get)(const char *), PromptMap *m);

/* 1: path is a file the prompts may change: a font archive (Font/Font<region>.Nin_NX_NVN.bfarc.zs), a message archive
   (Mals/<language>.Product.<n>.sarc.zs) or [UIT 0460] a layout archive other than Common (UI/LayoutArchive/...) */
int prompts_wants(const char *path);
/* [UIT 0458] 1: path is a font archive the button font is in */
int prompts_is_font_archive(const char *path);
/* [UIT 0458] 1: the setting asks for prompts other than Switch (Auto included; decided without asking the controller),
   so the font archives may grow and their resource size table entries are raised by UIT_PROMPTS_FONT_ROOM */
int prompts_fonts_may_grow(void);
#define UIT_PROMPTS_FONT_ROOM (16u << 10)
/* [UIT 0458] how many bytes the font archive at path may grow (fs.c: its size table entry was raised by that much);
   0 (no function, or a table that was not raised): the glyphs change in place only */
void prompts_set_font_room(size_t (*room)(const char *path));
size_t prompts_font_room(const char *path);

/* ---- the edits, on decoded data, in place (sizes never change). Each returns the number of things changed, 0 when
   none was needed, <0 when the data is not what it expects (then d is left as it was) ---- */
int prompts_common(uint8_t *d, size_t n, const RomfixMember *m, int nm, const PromptMap *map);
int prompts_font_archive(uint8_t *d, size_t n, const PromptMap *map);
/* [UIT 0458] the same with room: when the new glyphs do not all fit in place and the archive may grow by up to room
   bytes, *grown is a new archive (malloc'd, *grown_n bytes) and d is left as it was */
int prompts_font_archive_grow(uint8_t *d, size_t n, const PromptMap *map, size_t room, uint8_t **grown, size_t *grown_n);
/* [UIT 0460] a layout archive other than Common: its own button images, if it has any (0: none, nothing changed) */
int prompts_layout(uint8_t *d, size_t n, const RomfixMember *m, int nm, const PromptMap *map);
int prompts_mals(uint8_t *d, size_t n, const PromptMap *map);

/* [UIT 0595] the outline of code point cp of an OpenType CFF font (font units); 1: ok (ps_free it) */
int prompts_outline(const uint8_t *otf, size_t n, uint32_t cp, PShape *s, int *advance);

/* [UIT 0595] our icons with room for a key around them */
void prompts_full_size(int on);

/* ---- pieces, for tests ---- */
/* a bfotf (8-byte header, the rest XORed) as OpenType in place; 1 ok. Encoding again is the same call. */
int prompts_bfotf_xor(uint8_t *blob, size_t n);
/* edit an OpenType CFF font in place (map's font glyphs); >0 glyphs changed */
int prompts_otf(uint8_t *otf, size_t n, const PromptMap *map);
/* [UIT 0458] the same, or (when not every glyph fits in place and grow is set) a new font with room for them all in
   *out (malloc'd, *on bytes; otf left as it was) */
int prompts_otf_grow(uint8_t *otf, size_t n, const PromptMap *map, int grow, uint8_t **out, size_t *on);
/* the Type 2 charstring of icon fitted into advance (font units): bytes written to out (cap), or 0 */
size_t prompts_charstring(int icon, int advance, int nominal_width, uint8_t *out, size_t cap, int *xmin);
/* coverage mask (0..255, rows top down) of icon fitted into a size x size square with margin px */
void prompts_raster(int icon, int size, int margin, uint8_t *out);
uint32_t prompts_gob_offset(uint32_t x, uint32_t y, uint32_t width_gobs, uint32_t block_height);
#ifdef __cplusplus
}
#endif
#endif
