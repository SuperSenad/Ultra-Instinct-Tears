// [UIT 0492] HDR10 output (TOTK_HDR=1, Graphics > HDR > HDR output (test)). On only when it is asked for and the display
// reports an HDR10 (PQ, Rec. 2020) swapchain format; otherwise everything is SDR as before and the game's tonemap is not
// replaced, so nothing changes on an SDR display (the choice is made once, at the first question, and logged).
//   - the game's tonemap pass is swapped for shaders/hdr_tonemap.frag (src/gfx/vkb_hdr_spv.c; RenoDX's maths) and its
//     FSR 1 pass loses its output clamps, so the frame keeps its highlights above the HUD's white in its float targets;
//   - the replayer gives the present thread that float frame (src/gfx/vkb_hdr.c: the game's last full-screen copy of a
//     float target into the window's texture) in an RGBA16F image, or the 8-bit window texture when there is none
//     (menus, movies: shown as SDR at the HUD brightness);
//   - here: the encode pass (shaders/hdr_encode.comp: the colour profile in linear light, Rec. 709 -> 2020, PQ) into
//     an RGBA16F image, which FSR 1's 16-bit passes or the blit take to the A2B10G10R10 swapchain; the in-game overlay is
//     drawn into an 8-bit image of its own and blended over at the HUD brightness (shaders/hdr_ui.frag); F12
//     converts the swapchain's PQ back to sRGB (hdr_math.h).
//   TOTK_HDR_PEAK_NITS 400..10000 (1000)   TOTK_HDR_GAME_NITS 80..500 (203, paper white)
//   TOTK_HDR_UI_NITS 80..500 (203)         TOTK_HDR_HUE 0..100 (70, highlight hue correction) -- all live
// Adapted in part from totk-pc-recomp (runtime/vk_hdr.c, MIT; Copyright (c) 2026 Valiantsin Dzerakh).
#pragma once
#include "vk.h"
#include "hdr_math.h"

int uit_hdr_wanted(void);   // TOTK_HDR=1 (any thread)
int uit_hdr_on(void);       // wanted and the display reports HDR10 (decided once; any thread after vk_init)
// the encode or the overlay's blend could not be made (any thread): the present goes back to an SDR swapchain and the
// 8-bit picture for the rest of the run, rather than a black or overlay-less HDR one
int vkp_hdr_failed(void);
const uint32_t *uit_hdr_tonemap_spv(size_t *words);   // shaders/hdr_tonemap.frag's SPIR-V

// the settings (any thread; the overlay's changes are read by the next frame)
double uit_hdr_value(int which);
void uit_hdr_set_value(int which, double v);
void uit_hdr_support_values(float out[4]);   // the tonemap's constants (support buffer byte UIT_HDR_SUPPORT_OFF)

// Present thread. The HDR10 format among the surface's (1, *out) or 0.
int vkp_hdr_pick_format(const VkSurfaceFormatKHR *fm, uint32_t n, VkSurfaceFormatKHR *out);
// a new swapchain (its metadata, the overlay's images); VK_NULL_HANDLE: it is going (the caller waited for its work)
void vkp_hdr_swapchain(VkSwapchainKHR sc, VkExtent2D size);
// src's crop (TRANSFER_SRC_OPTIMAL, sampled; format src_fmt: R16G16B16A16_SFLOAT linear, or 8-bit sRGB bytes) encoded
// into this file's RGBA16F image (TRANSFER_SRC_OPTIMAL, the crop's size at 0, 0; src left in TRANSFER_SRC_OPTIMAL).
// VK_NULL_HANDLE: unavailable (the caller shows black). As vkp_color_record, the next call waits for this one's fence.
VkImage vkp_hdr_encode(VkCommandBuffer cb, VkImage src, VkFormat src_fmt, const int crop[4]);
// The overlay: draws it (overlay_vk.c) into the slot's 8-bit image and blends that over the swapchain image img
// (TRANSFER_DST_OPTIMAL; left in PRESENT_SRC_KHR on 1). 0: nothing recorded (the caller makes the transition).
int vkp_hdr_overlay(VkCommandBuffer cb, VkImage img, uint32_t idx, VkFormat format, VkExtent2D size, unsigned slot,
                    const VkFence *fences, unsigned nfences);
