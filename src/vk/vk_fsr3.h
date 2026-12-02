// [UIT 0487] AMD FSR 3.1 temporal upscaler (src/vk/vk_fsr3.cpp): the FidelityFX SDK 1.1.4's upscaler
// (third_party/FidelityFX, MIT) on the SDK's Vulkan backend, driven directly (no ffx-api DLL: nothing is downloaded or
// shipped). Graphics > Image quality > Upscaler: AMD FSR 3.1. It runs where DLSS runs (src/gfx/vkb_dlss.c): the same
// scene colour, depth, motion vectors and jitter. Plain C interface: the SDK is C++.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "vk.h"
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    VkImage color;              // the scene (level 0, layer 0), w x h
    VkFormat color_format;
    VkImage depth;              // its D32F depth (level 0, layer 0), w x h
    VkImage mv;                 // RG16F motion vectors, w x h, render pixels, without the jitter
    VkImage out;                // RGBA16F with storage, ow x oh
    uint32_t w, h, ow, oh;
    float jx, jy;               // the jitter the scene was drawn with, render pixels
    float near_z, far_z, fov_y; // the camera's planes and vertical field of view (radians)
    float dt_ms;                // time since the last upscaled frame
    int reset;                  // no usable history
    int hdr;                    // the colour is linear light (else display colour)
    float sharpness;            // FSR 3.1's own RCAS on its output, 0..1 (0: left out)
} Fsr3Frame;

// Records FSR 3.1 into cb: every image in VK_IMAGE_LAYOUT_GENERAL (left so), no pass open. The context is made at the
// first call and again when the output size or the colour kind changes. 0: failed (logged; FSR 3.1 off for the run).
int fsr3_dispatch(VkCommandBuffer cb, const Fsr3Frame *f);
int fsr3_failed(void);          // 1 after a failure: the caller falls back (the game's upscale, FSR 1 at present)
void fsr3_release(void);        // before the device goes away
int vk_fsr3_blob(uint32_t pass, uint32_t options, void *out);   // the SDK's blob lookup for the upscaler

#ifdef __cplusplus
}
#endif
