// [UIT 0488] Colour adjustment at the present (present_color.c): brightness, contrast, saturation, gamma and warmth of
// the picture on its way to the window, as a colour profile (Graphics > Colour > Colour profile) or Custom values.
// It works on a copy: the present thread's copy of the game's frame is read and an image of this file's own is
// written, which FSR 1 or the blit then takes to the window in its place. The game's own images are never changed,
// and the in-game overlay (drawn later, straight into the window's image) is not adjusted. All live.
//   TOTK_COLOR_PRESET      default (nothing recorded) | vivid | clarity | warm | cool | custom
//   TOTK_COLOR_BRIGHTNESS  -30..30 (% added; custom only)      TOTK_COLOR_CONTRAST   70..150 (%, 100 unchanged)
//   TOTK_COLOR_SATURATION  0..200 (%, 100 unchanged)           TOTK_COLOR_GAMMA      0.8..1.2 (exponent, 1 unchanged)
//   TOTK_COLOR_WARMTH      -50..50 (warmer above 0, cooler below)
#pragma once
#include "vk.h"
#include "color_math.h"

// Present thread: when a profile other than the game's own is in use, records the adjustment of src's rectangle crop
// (src in TRANSFER_SRC_OPTIMAL, usage SAMPLED, format B8G8R8A8_UNORM; left so) into this file's image and returns it
// (in TRANSFER_SRC_OPTIMAL, format R8G8B8A8_UNORM, the crop's size at 0, 0). VK_NULL_HANDLE: nothing recorded, use src.
// The caller waits for the submit's fence before the next call, as for vkp_fsr_record.
VkImage vkp_color_record(VkCommandBuffer cb, VkImage src, const int crop[4]);

// The overlay (any thread): the profile (index in UIT_COLOR_PRESETS) and the custom values (UIT_COLOR_* below).
int vkp_color_preset(void);
void vkp_color_set_preset(int i);
double vkp_color_value(int which);
// [UIT 0492] the profile's constants now (as vkp_color_record would use them); 0: the game's own colours
int vkp_color_consts_now(float adj[4], float adj2[4]);
void vkp_color_set_value(int which, double v);
