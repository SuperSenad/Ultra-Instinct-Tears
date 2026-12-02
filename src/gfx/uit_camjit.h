// [UIT 0491] The upscaler's jitter in the game's camera (TOTK_DLSS_CAM_JITTER=1, Graphics > Image quality > Jitter
// through the game's camera (test); 1.4.3 only). Adapted from totk-pc-recomp (runtime/vk_dlaa.c, "jitter in the game's
// camera (1.4.3)", MIT; licence in third_party/licenses).
// Copyright (c) 2026 Valiantsin Dzerakh (the parts adapted from totk-pc-recomp; licenses/valentderah-totk-recomp.txt)
// Why: with the viewport moved, the scene's draws are jittered but the camera the game rebuilds positions with in its
// full-screen passes is not, so those passes put a surface's points half a pixel of depth slope off; on water seen at a
// low angle the reflections flicker with the jitter's phase. With the offset in the camera itself both agree.
// How: tools/lifter/patches.py hooks the two 64-byte memcpy calls in main+0xe31d4 that copy each camera's projection
// (block offset 0x70) and view-projection (0x30) into its uniform block. A perspective, symmetric camera with the
// scene's aspect gets the offset in its projection's centre terms and the same in its view-projection; shadow cascades
// (orthographic) and off-centre cameras (the inventory's) stay as they are. The offset moves on at the first projection
// after each of the game's presents. The DLSS / FSR 3.1 walk (vkb_dlss.c) finds the offset back in its copy of the
// scene camera, only when it is one given here, takes it as this frame's jitter, and unjitters the copy for the motion
// vectors; the viewport is then not moved.
#pragma once
#include <stdint.h>

int uit_camjit_on(void);                                   // the game's thread, at each hooked copy
void uit_camjit_copied(int which, uint64_t dst, uint64_t off);   // which: 0 the projection's copy, 1 the view-projection's
void uit_camjit_present(void);                             // the game's present (hle_nvn.c)
int uit_camjit_available(void);                            // the lift has the hooks (main_camjit_patch)
int uit_camjit_wanted(void);                               // the setting
// The walk (vkb_dlss.c): the offset (clip units) block blk's camera copy cam (84 floats, VP at 12, P at 28) carries,
// when it is one given here; then the copy is unjittered in place. 0: none (the viewport jitter's frame or no offset).
int uit_camjit_take(uint64_t blk, float *cam, float *sx, float *sy);
