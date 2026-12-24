// [UIT 0585] Photo mode: the world stands still, the camera flies free, the HUD is gone, and any picture can be saved.
// Opened with a key (Game > Photo mode > Photo mode key, TOTK_PHOTO_KEY, F2), a controller combo (TOTK_PHOTO_PAD, none by
// default) or the in-game overlay (Overlay & tools > Photo mode).
#pragma once
#include <stdint.h>
#include "uit_photo_math.h"

struct Cpu;

// ---- the window thread
int uit_photo_available(void);              // the lift has the camera hook (main_photo_patch)
const char *uit_photo_enter(void);          // NULL: on its way; else why not
void uit_photo_leave(void);
int uit_photo_active(void);                 // from the ask until the game runs again
const char *uit_photo_note(void);           // why it ended or did not start, once (NULL: nothing)
void uit_photo_input(const UitPhotoIn *in); // what is held now (stays until the next one)
void uit_photo_look(double yaw, double pitch);   // the mouse: radians, added up
void uit_photo_wheel(double steps);         // closer / further
void uit_photo_home(void);                  // the camera goes back to where it was

// ---- the game's threads
// main+0x6287a4 (tools/lifter/patches.py PHOTO): the game's camera is about to become the picture's
void uit_photo_camera(struct Cpu *c);
void uit_photo_present(uint64_t now_ns);    // hle_nvn.c, once a frame
