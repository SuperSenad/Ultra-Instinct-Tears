// Window presentation through Vulkan: the swapchain and a present thread. The replayer (src/gfx/backend_vk.c) copies
// each frame the game presents into one of three output images; the present thread shows the newest one, scaled to
// the window with the game's aspect ratio. Until the first game frame, a colour cycling per frame shows that frames
// arrive.
#pragma once
#include <stdint.h>

#include "vk.h"

typedef struct SDL_Window SDL_Window;

int vkp_init(SDL_Window *window);   // 1 = ready; on failure logs why and returns 0 (the game runs without a picture)
void vkp_frame(void);               // the game presented a frame without a picture (null device): count it, cycle colour
// [UIT 0177] present the last game picture again (with the overlay as it is now): for an overlay change while the game
// sends no frames (it waits in the keyboard dialog). Not a game frame: vkp_frames does not count it.
void vkp_repaint(void);
void vkp_resized(void);             // the window changed size: the swapchain is rebuilt before the next present
uint64_t vkp_presented(void);       // frames shown so far
uint64_t vkp_frames(void);          // frames the game presented so far
int vkp_active(void);               // a window with a swapchain is there (else the replayer skips the copy)

// Output images (replay thread): acquire one of width x height (B8G8R8A8_UNORM, created / resized here), record the
// copy of the game's frame into it (layout UNDEFINED -> TRANSFER_DST -> TRANSFER_SRC), then hand it over with the
// timeline value after which the copy is done. -1 = none free (the frame is dropped).
int vkp_out_acquire(uint32_t width, uint32_t height, VkImage *image);
// [UIT 0492] f16: an R16G16B16A16_SFLOAT image (HDR10's float frame) instead of B8G8R8A8_UNORM
int vkp_out_acquire_fmt(uint32_t width, uint32_t height, int f16, VkImage *image);
// [UIT 0574] slot's second image, for the picture frame generation makes between the last frame and this one: same size, 8-bit,
// written before vkp_out_ready and left in TRANSFER_SRC. _made: it holds one; the present thread shows it first. 0: no memory.
int vkp_out_gen(int slot, VkImage *image);
void vkp_out_gen_made(int slot);
void vkp_out_ready(int slot, VkSemaphore timeline, uint64_t value, const int crop[4], uint64_t frame);   // frame: [UIT 0545] the game frame in it (latency.h; 0: not known)

// [UIT 0346] a screenshot (src/host/screenshot.c): the next frame with a game picture is copied, as shown but without
// the overlay and the bars around it, into a buffer the host reads (only that frame: no copy, no buffer otherwise).
// The present thread hands it to uit_shot_ready. Any thread.
typedef struct {
    const uint8_t *px;               // w * h pixels, 4 bytes each, rows pitch bytes apart
    uint32_t w, h, pitch;
    int bgr;                         // 1: B G R x bytes, 0: R G B x
    int pq10;                        // [UIT 0492] HDR10: 10-bit PQ pixels (1 A2B10G10R10, 2 A2R10G10B10), made sRGB on saving
    double ui_nits;                  // with pq10: the HUD's white (255 in the PNG)
    VkBuffer buf;
    VkDeviceMemory mem;
} VkpShot;
int vkp_screenshot(void);          // 0: one was already asked for (still waiting for a frame)
void vkp_shot_release(VkpShot *s);   // any thread, once the pixels are no longer read
