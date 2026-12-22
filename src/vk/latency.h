// [UIT 0490] Low latency (Graphics > Display > Low latency (test), TOTK_REFLEX = off | auto | on | boost; read at start):
// NVIDIA Reflex through VK_NV_low_latency2, or AMD Anti-Lag 2 through VK_AMD_anti_lag ("auto" on a GPU without
// Reflex). Both hold the game's next frame back just long enough that input is read as late as the GPU allows, which
// lowers the time from a button press to the screen when the GPU is the limit. "boost" also keeps NVIDIA's clocks up.
// Fail-closed: off (no extension enabled, nothing called) unless the setting asks and the driver offers the extension
// and its functions. [UIT 0545] A sleep that is not signalled within about one frame is given up on for that frame, and
// when that keeps happening Reflex is off for the session (latency_rules.h; TOTK_REFLEX_GUARD=0: 50 ms, as before).
#pragma once
#include "vk.h"

int vk_latency_wanted(void);           // 0 off, 1 auto, 2 on, 3 boost (TOTK_REFLEX)
void vk_latency_device(void);          // after vkCreateDevice: the functions; vkc.latency set (0 none, 1 Reflex, 2 Anti-Lag 2)
const void *vk_latency_swapchain_next(const void *next);   // the swapchain's pNext chain (Reflex: latency mode on)
void vk_latency_swapchain(VkSwapchainKHR sc);   // created (VK_NULL_HANDLE: about to be destroyed); present thread
// the present thread around vkQueuePresentKHR: the present id to chain (0: none) and the markers. shown: [UIT 0545] the
// game frame in the picture being shown (uit_latency_frame_end's number; 0: none)
uint64_t vk_latency_present_begin(uint64_t shown);
void vk_latency_present_end(uint64_t id);
// [UIT 0547] around the frame's real queue submits (the submit thread, or the thread that submits), in queue order.
// tag: sets the frame's start markers at its first submit; returns the structure to chain to the VkSubmitInfo2 (in *t),
// or next itself (Reflex off, TOTK_REFLEX_SUBMITS=0, or work of no game frame). submitted: after the frame's last one.
const void *vk_latency_tag(uint64_t frame, VkLatencySubmissionPresentIdNV *t, const void *next);
void vk_latency_submitted(uint64_t frame);
const void *vk_latency_present_tag(uint64_t id, VkLatencySubmissionPresentIdNV *t, const void *next);   // the present thread's own submit
// the game's thread (nvnQueuePresentTexture): frame's simulation and submission ended; then the sleep before the next one
void uit_latency_frame_end(uint64_t frame);
