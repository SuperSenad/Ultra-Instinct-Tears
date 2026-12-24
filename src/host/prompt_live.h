// [UIT 0595] Keyboard and mouse prompts that take turns with the controller's, live (Game > Keyboard keys > Keyboard and
// mouse prompts, TOTK_KEY_PROMPTS): touch a key or the mouse and every prompt on the screen shows the key you set for it;
// touch the controller and its own buttons are back (whatever Button prompts is set to).
//
//   TOTK_KEY_PROMPTS=auto (default, also absent) | always | off
//
// How: the game draws its text from one large picture of all letters it has used (its font texture, R8), and the action
// prompt from small button pictures. Both are found when they are copied to the graphics card, and the other picture is
// put into that copy (src/gfx/vkb_tex.c). Nothing in the game's memory or files is written for a switch, so it takes one
// frame and also changes what is on the screen already. A button is recognized by its picture: the outlines come from the
// fonts the game is given (prompts.c), drawn the way the game draws them; what is not recognized stays as it is.
// The letters on the keys are the game's own text font, read from the player's files; the shapes are our own.
#ifndef UIT_PROMPT_LIVE_H
#define UIT_PROMPT_LIVE_H
#include <stddef.h>
#include <stdint.h>
#include "prompts.h"
#ifdef __cplusplus
extern "C" {
#endif
int prompt_live_on(void);                    // the setting: not off
void prompt_live_device(int keyboard);       // what the player just used (any thread)
void prompt_live_keys(const char *(*value)(void *ctx, const char *env), void *ctx);   // the keys as they are now (the overlay can change them)
void prompt_live_mouse(int on);              // the mouse camera
int prompt_live_keyboard(void);              // the prompts now: 1 the keyboard's
uint32_t prompt_live_gen(void);              // changes with it

// the four faded letters of the action prompt: a character of the text font that no text of the game uses stands in for
// each, so that they can be told from ordinary letters; 0: not for this file
uint16_t prompt_live_letter(int button);

// ---- what the game is given (romfix.c, prompts.c)
void prompt_live_fonts(const uint8_t *sarc, size_t n, const PromptMap *map);   // a font archive as it is served
void prompt_live_image(int button, int variant, const uint8_t *tiled, size_t n, int w, int h);   // a button picture of a layout archive as it is served; button: PB_*, or PL_LSTICK
enum { PL_LSTICK = 100 };

// ---- the copies on the graphics card (vkb_tex.c). Pictures are R8 rows, w x h.
typedef struct { int x, y, w, h, pitch; const uint8_t *px; } PromptPaint;
// rows [y0, y1) of the font texture `key` (w x h, all of it: pitch w) as the game wrote them: finds the buttons in what changed
void prompt_live_atlas(uint64_t key, int w, int h, int y0, int y1, const uint8_t *rows);
// calls draw for each picture to put over that texture now; back: also the game's own (after a switch)
void prompt_live_atlas_paint(uint64_t key, int back, void (*draw)(void *, const PromptPaint *), void *ctx);
int prompt_live_image_find(const uint8_t *tiled, size_t n);              // a button picture by its bytes: its number, -1: none
int prompt_live_image_px(int i, uint8_t *out, size_t n);                 // the keyboard's now (1), or the game's own stays (0)

struct PromptKeyName { const char *env, *def; };
extern const struct PromptKeyName prompt_key_names[16];
// ---- for tests
int prompt_live_art(int id, int w, int h, double scale, uint8_t *out);   // a prompt's keyboard picture, centred
void prompt_live_reset(void);
#ifdef __cplusplus
}
#endif
#endif
