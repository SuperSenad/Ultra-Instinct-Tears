// [UIT 0510] The direct mouse camera (mouse_direct.c): the mouse turns the game's free camera by an angle, not through
// the right stick. Game > Mouse > Camera feel (TOTK_MOUSE_MODE: unset = direct, stick = the right stick as before).
#pragma once
#include <stdint.h>

struct Cpu;

// The window thread: the settings (start and the in-game overlay) and the raw counts as they come
void uit_md_setup(int direct, double sens, double aim_mult, int invert_y);   // aim_mult <= 0: the bow as the camera
void uit_md_add(double dx, double dy);
void uit_md_clear(void);                 // focus lost, mouse camera off: nothing left over
int uit_md_available(void);              // the lift has the camera hooks (main_mouse_direct_patch)
int uit_md_direct(void);                 // direct chosen and available
// The pointer may be shown: the game's camera has been stopped (a menu, the map, a pause, loading) for a moment
int uit_md_menu(uint64_t now_ns);
int uit_md_blocked(void);                // [UIT 0585] a menu or a scene has the camera now

// The controller read (overrides_input.c): whether the right stick takes the mouse this frame (the stick style, an
// older lift, or a camera the hooks do not reach), the counts for it, the buttons held and whether a wheel or strip
// picker has the mouse
int uit_md_stick_owns(uint64_t now_ns);
void uit_md_take(uint64_t now_ns, double *dx, double *dy);
void uit_md_set_buttons(uint64_t buttons, int picker);
// While Ultrahand holds something, a shake of the mouse swings the right stick with it (-1 / +1, 0: none), so a
// fused part can be shaken off as with a stick
int uit_md_shake(void);

// The game's camera code (tools/lifter/patches.py, the MOUSE sites; each then runs the instruction it replaced)
void uit_md_camera_input(struct Cpu *c);
void uit_md_camera_activity(struct Cpu *c);
void uit_md_orbit_begin(struct Cpu *c);
void uit_md_orbit_state(struct Cpu *c);
void uit_md_orbit_angles(struct Cpu *c);
void uit_md_hand_input(struct Cpu *c);
void uit_md_load(struct Cpu *c, int site);
