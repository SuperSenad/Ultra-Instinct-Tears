// [UIT 0574] AMD FSR 3 frame generation (src/vk/vk_fg.cpp): the FidelityFX SDK 1.1.4's optical flow and frame
// interpolation (third_party/FidelityFX, MIT) on the SDK's Vulkan backend. Graphics > Upscaling > Frame generation.
// It needs what an upscaler with motion vectors makes, so it runs beside FSR 3.1 and DLSS only (src/gfx/vkb_dlss.c).
//
// A frame, in the order of the calls (one call at a time; all of it in the replay's command buffers):
// 1. vk_fg_scene   after the upscaler: the scene's depth and motion vectors
// 2. vk_fg_hudless then: the upscaled picture, before the game draws its HUD over it
// 3. vk_fg_generate at the game's present: the picture between the last frame and this one
// 4. vk_fg_end     always, once per present
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "vk.h"

int vk_fg_on(void);             // TOTK_FRAME_GEN=1, not HDR10, and nothing failed so far

typedef struct {
    VkImage depth, mv;          // D32F and RG16F (render pixels, last frame's position minus this one's, no jitter), GENERAL
    uint32_t w, h;              // the scene's size
    uint32_t ow, oh;            // the finished picture's size
    float jx, jy;               // the jitter the scene was drawn with, render pixels
    float near_z, far_z, fov_y; // standard depth (0 near); radians
    int reset;                  // no history (the first frame, a camera cut)
} FgScene;
int vk_fg_scene(VkCommandBuffer cb, const FgScene *s);
// src (view, fmt): w x h, readable in layout SHADER_READ_ONLY_OPTIMAL. A float picture is encoded to sRGB as the game's last
// draw does it, so that outside the HUD it is byte for byte the finished picture: that is how the SDK finds the HUD.
int vk_fg_hudless(VkCommandBuffer cb, VkImage src, VkImageView view, VkFormat fmt, uint32_t w, uint32_t h);
int vk_fg_ready(void);          // 1 when both were done this frame
// win: the finished picture with the HUD, 8-bit, GENERAL, sampled usage. The new picture (RGBA8, w x h, GENERAL; valid until the
// call after the next one), or VK_NULL_HANDLE: none this frame. *reset: made without history (a copy of the frame: not shown).
VkImage vk_fg_generate(VkCommandBuffer cb, VkImage win, VkFormat fmt, uint32_t w, uint32_t h);
void vk_fg_end(void);
void vk_fg_release(void);
int vk_fg_blob(uint32_t effect, uint32_t pass, uint32_t options, void *out);   // the SDK's shader lookup (vk_fsr3.cpp)

#ifdef __cplusplus
}
#endif
