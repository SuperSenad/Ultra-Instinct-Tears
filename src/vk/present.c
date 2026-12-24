// Vulkan presentation (see present.h). The functions are loaded through SDL's vkGetInstanceProcAddr, so the exe does
// not link vulkan-1 and starts (without a picture) on a machine with no Vulkan driver.
// The present thread waits for a frame from the game, acquires a swapchain image, fits the newest game frame into it
// (the replayer's output image) and presents it. The game never waits on the display here; its pacing comes from the vsync events (front_win.c).
// Mailbox when the surface offers it (the newest frame wins, no tearing), FIFO otherwise.
// [UIT 0066] TOTK_PRESENT_MODE (auto / mailbox / fifo / immediate) and TOTK_TRIPLE_BUFFER (auto / on / off) choose
// otherwise; the default (auto, auto) is the above with minImageCount + 1 images.
// [UIT 0068] With TOTK_ASPECT the picture is shown at that shape (uit_present_aspect), not the canvas's own.
// [UIT 0346] vkp_screenshot: the next frame with a game picture is also copied to a host buffer (shot_record).
#include "present.h"
#include "present_fsr.h"
#include "present_color.h"   // [UIT 0488]
#include "present_hdr.h"   // [UIT 0492]
#include "latency.h"   // [UIT 0490]
#include "fg_pace.h"   // [UIT 0574]
#include "even_pace.h"   // [UIT 0591]
#include "../runtime/platform.h"
#include "overlay_vk.h"
#include "../host/overlay_share.h"
#include "vk.h"
#include "../host/uit_display.h"
#include "../host/uit_live.h"
#include "../host/screenshot.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/logline.h"   // [UIT 0362] uit_logline: one write per line
#define LOG(...) uit_logline("[totk-vk] " __VA_ARGS__)
#define FRAMES 2          // frames in flight
#define MAX_IMAGES 8
int vk_fg_on(void);   // vk_fg.cpp

static SDL_Window *g_window;
static VkSwapchainKHR swapchain;
static VkFormat format;
static VkExtent2D extent;
static VkImage images[MAX_IMAGES];
static uint32_t nimages;
static VkSemaphore image_ready[FRAMES], render_done[MAX_IMAGES];
static VkFence in_flight[FRAMES];
static VkCommandPool pool;
static VkCommandBuffer cmd[FRAMES];
static VkPresentModeKHR mode;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static uint64_t frames_in;           // under mu
static _Atomic uint64_t presented;
static _Atomic int resized;
static _Atomic int shot_req;       // [UIT 0346] a screenshot was asked for
static int shot_src;               // the swapchain images can be copied from
static int hdr_sc;                 // [UIT 0492] the swapchain is HDR10 (PQ, Rec. 2020)

// Command buffers and sync objects of the present thread (the device is vk.c's).
static int create_present_objects(void) {
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                  .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = vkc.family};
    if (!vk_check(vk.vkCreateCommandPool(vkc.device, &pi, NULL, &pool), "vkCreateCommandPool")) return 0;
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = FRAMES};
    if (!vk_check(vk.vkAllocateCommandBuffers(vkc.device, &ai, cmd), "vkAllocateCommandBuffers")) return 0;
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    for (int i = 0; i < FRAMES; i++)
        if (!vk_check(vk.vkCreateSemaphore(vkc.device, &si, NULL, &image_ready[i]), "vkCreateSemaphore") ||
            !vk_check(vk.vkCreateFence(vkc.device, &fi, NULL, &in_flight[i]), "vkCreateFence")) return 0;
    return 1;
}

static void destroy_swapchain(void) {
    vk_latency_swapchain(VK_NULL_HANDLE);   // [UIT 0490] the game's thread no longer sleeps on it
    ovk_swapchain_gone();   // [UIT 0172] the overlay's views of the images (the callers waited for the present work)
    if (hdr_sc) vkp_hdr_swapchain(VK_NULL_HANDLE, (VkExtent2D){0, 0});   // [UIT 0492]
    for (uint32_t i = 0; i < nimages; i++) vk.vkDestroySemaphore(vkc.device, render_done[i], NULL);
    if (swapchain) vk.vkDestroySwapchainKHR(vkc.device, swapchain, NULL);
    swapchain = VK_NULL_HANDLE;
    nimages = 0;
}

// [UIT 0170] the in-game overlay's choice of present mode / triple buffering (-1: the cfg's, read below); a change
// rebuilds the swapchain before the next present (as a resize does), on the present thread
static _Atomic int g_pm_override = -1, g_tb_override = -1;
static _Atomic int g_mode_now = -1;   // the current swapchain's mode, for the overlay
static int env_choice(const char *name, const char *const *names, int n) {
    const char *e = getenv(name);
    if (!e || !*e) return 0;
    for (int i = 1; i < n; i++) if (!SDL_strcasecmp(e, names[i])) return i;
    if (!strcmp(name, "TOTK_TRIPLE_BUFFER")) return !strcmp(e, "1") ? 1 : !strcmp(e, "0") ? 2 : 0;
    return 0;
}
static const char *const k_pm_names[] = {"auto", "mailbox", "fifo", "immediate"}, *const k_tb_names[] = {"auto", "on", "off"};
int vkp_present_mode_choice(void) {
    int v = atomic_load(&g_pm_override);
    return v >= 0 ? v : env_choice("TOTK_PRESENT_MODE", k_pm_names, 4);
}
int vkp_triple_buffer_choice(void) {
    int v = atomic_load(&g_tb_override);
    return v >= 0 ? v : env_choice("TOTK_TRIPLE_BUFFER", k_tb_names, 3);
}
void vkp_set_present_mode(int m) {
    if (m < 0 || m > 3 || m == vkp_present_mode_choice()) return;
    atomic_store(&g_pm_override, m);
    atomic_store(&resized, 1);
}
void vkp_set_triple_buffer(int t) {
    if (t < 0 || t > 2 || t == vkp_triple_buffer_choice()) return;
    atomic_store(&g_tb_override, t);
    atomic_store(&resized, 1);
}
const char *vkp_present_mode_name(void) {
    int m = atomic_load(&g_mode_now);
    return m == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : m == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate" : m < 0 ? "none" : "fifo";
}

// 0: the window has no area now (minimised) — try again later
static int create_swapchain(void) {
    VkSurfaceCapabilitiesKHR caps;
    if (!vk_check(vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vkc.gpu, vkc.surface, &caps), "surface capabilities")) return 0;
    extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        int w, h;
        SDL_GetWindowSizeInPixels(g_window, &w, &h);
        extent = (VkExtent2D){(uint32_t)w, (uint32_t)h};
    }
    if (!extent.width || !extent.height) return 0;
    uint32_t nf = 0;
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(vkc.gpu, vkc.surface, &nf, NULL);
    VkSurfaceFormatKHR *fm = calloc(nf ? nf : 1, sizeof *fm);
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(vkc.gpu, vkc.surface, &nf, fm);
    VkSurfaceFormatKHR pick = fm[0];
    for (uint32_t i = 0; i < nf; i++)
        if ((fm[i].format == VK_FORMAT_B8G8R8A8_UNORM || fm[i].format == VK_FORMAT_R8G8B8A8_UNORM) &&
            fm[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { pick = fm[i]; break; }
    // [UIT 0492] TOTK_HDR=1 with a display that reports HDR10: that format (present_hdr.c decided so for the run)
    VkSurfaceFormatKHR hf;
    hdr_sc = uit_hdr_on() && !vkp_hdr_failed() && vkp_hdr_pick_format(fm, nf, &hf);
    if (hdr_sc) pick = hf;
    else if (uit_hdr_on()) LOG("[UIT 0492] the display no longer reports HDR10: this swapchain is SDR (black picture until it does)");
    free(fm);
    format = pick.format;
    uint32_t nm = 0;
    vk.vkGetPhysicalDeviceSurfacePresentModesKHR(vkc.gpu, vkc.surface, &nm, NULL);
    VkPresentModeKHR modes[16];
    if (nm > 16) nm = 16;
    vk.vkGetPhysicalDeviceSurfacePresentModesKHR(vkc.gpu, vkc.surface, &nm, modes);
    int has_mailbox = 0, has_immediate = 0;
    for (uint32_t i = 0; i < nm; i++) {
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) has_mailbox = 1;
        if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) has_immediate = 1;
    }
    const char *pm = getenv("TOTK_PRESENT_MODE");
    int pmc = vkp_present_mode_choice(), tbc = vkp_triple_buffer_choice();   // [UIT 0170] the overlay's, else the cfg's
    int want_fifo = pmc == 2, want_imm = pmc == 3, want_mailbox = pmc == 1;
    int triple = tbc == 1, dbl = tbc == 2;
    mode = VK_PRESENT_MODE_FIFO_KHR;   // FIFO is always there (Vulkan requires it)
    if (want_imm && has_immediate) mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if (!want_fifo && has_mailbox) mode = VK_PRESENT_MODE_MAILBOX_KHR;
    static int said;
    if (!said++) {
        if (want_imm && !has_immediate) LOG("TOTK_PRESENT_MODE=immediate: the display does not offer it, %s", has_mailbox ? "mailbox" : "fifo");
        if (pm && *pm && SDL_strcasecmp(pm, "auto") && SDL_strcasecmp(pm, "fifo") && SDL_strcasecmp(pm, "immediate") && SDL_strcasecmp(pm, "mailbox"))
            LOG("TOTK_PRESENT_MODE=%s is not auto, mailbox, fifo or immediate: auto", pm);
        if (pm && !SDL_strcasecmp(pm, "mailbox") && !has_mailbox) LOG("TOTK_PRESENT_MODE=mailbox: the display does not offer it, fifo");
    }
    (void)want_mailbox;   // mailbox and automatic pick the same: mailbox when offered
    atomic_store(&g_mode_now, (int)mode);
    uint32_t count = caps.minImageCount + 1;
    if (triple && count < 3) count = 3;               // three images: one shown, one queued, one being drawn
    if (vk_fg_on() && mode == VK_PRESENT_MODE_MAILBOX_KHR && count < 4) count = 4;   // [UIT 0579] two pictures a frame
    if (dbl) count = caps.minImageCount > 2 ? caps.minImageCount : 2;   // as few as the display allows
    if (caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;
    if (count > MAX_IMAGES) count = MAX_IMAGES;
    shot_src = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;   // [UIT 0346] screenshots
    VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .pNext = vk_latency_swapchain_next(NULL), .surface = vkc.surface,
        .minImageCount = count, .imageFormat = format, .imageColorSpace = pick.colorSpace, .imageExtent = extent,
        .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                             (shot_src ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = mode, .clipped = VK_TRUE};
    if (!vk_check(vk.vkCreateSwapchainKHR(vkc.device, &ci, NULL, &swapchain), "vkCreateSwapchainKHR")) return 0;
    vk_latency_swapchain(swapchain);   // [UIT 0490]
    if (hdr_sc) vkp_hdr_swapchain(swapchain, extent);   // [UIT 0492] metadata
    nimages = MAX_IMAGES;
    vk.vkGetSwapchainImagesKHR(vkc.device, swapchain, &nimages, images);
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < nimages; i++) vk.vkCreateSemaphore(vkc.device, &si, NULL, &render_done[i]);
    LOG("swapchain %ux%u, %u images, %s", extent.width, extent.height, nimages,
        mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate" : "fifo");
    return 1;
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src,
                    VkAccessFlags dst, VkPipelineStageFlags s0, VkPipelineStageFlags s1) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src, .dstAccessMask = dst,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vk.vkCmdPipelineBarrier(cb, s0, s1, 0, 0, NULL, 0, NULL, 1, &b);
}

// Until the first game frame (and for the null device): a colour that cycles with the frame number.
static VkClearColorValue frame_colour(uint64_t n) {
    float t = (float)(n % 240) / 240.0f * 6.2831853f;
    return (VkClearColorValue){{0.15f + 0.1f * sinf(t), 0.15f + 0.1f * sinf(t + 2.094f), 0.2f + 0.1f * sinf(t + 4.188f), 1}};
}

// ---- output images: written by the replay thread, shown by the present thread
#define OUTS 4   // [UIT 0579] the fourth only with frame generation or even frame timing (outs_n)
static int outs_n(void) { return vk_fg_on() || totk_even_frames() ? OUTS : 3; }
typedef struct {
    VkImage img; VkDeviceMemory mem; uint32_t w, h;
    int f16;                     // [UIT 0492] R16G16B16A16_SFLOAT (HDR10: the game's float frame), else B8G8R8A8_UNORM
    int state;                   // 0 free, 1 written (pending), 2 being shown
    uint64_t seq;                // when it was written (newest pending wins)
    VkSemaphore timeline; uint64_t value; int crop[4];
    uint64_t frame;              // [UIT 0545] the game frame in it, for vk_latency_present_begin
    VkImage gen; VkDeviceMemory gen_mem; int has_gen;   // [UIT 0574] frame generation's picture before it (vkp_out_gen)
} out_t;
static out_t g_out[OUTS];
static uint64_t g_out_seq;       // under mu
// [UIT 0177] vkp_repaint: the last game picture shown again (the overlay changed while the game sends no frames, e.g.
// the keyboard dialog while the game waits in ShowKeyboard). Under mu: the slot it was in, until written again.
static int g_last_out = -1;
static uint64_t repaints;

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < vkc.memory.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (vkc.memory.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

// ---- [UIT 0346] screenshots
int vkp_screenshot(void) { return !atomic_exchange(&shot_req, 1); }

void vkp_shot_release(VkpShot *s) {
    if (!s) return;
    if (s->mem) vk.vkFreeMemory(vkc.device, s->mem, NULL);   // unmaps it
    if (s->buf) vk.vkDestroyBuffer(vkc.device, s->buf, NULL);
    free(s);
}

// Records the copy of the shown picture (dx, dy, dw, dh of img, in TRANSFER_DST, left so) into a new host buffer.
// NULL (and the reason to screenshot.c) when it cannot.
static VkpShot *shot_record(VkCommandBuffer cb, VkImage img, int dx, int dy, int dw, int dh) {
    int bgr = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
    // [UIT 0492] HDR10: the 10-bit PQ pixels, made sRGB by screenshot.c (hdr_math.h uit_hdr_to_srgb8)
    int pq = hdr_sc ? (format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? 1 : format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ? 2 : 0) : 0;
    if (!shot_src || (!bgr && !pq && format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_R8G8B8A8_SRGB)) {
        LOG("screenshot: the window's image (format %d) cannot be read back", (int)format);
        uit_shot_failed("the display's picture cannot be read back");
        return NULL;
    }
    if (dw <= 0 || dh <= 0) { uit_shot_failed("the window has no picture"); return NULL; }
    VkpShot *s = calloc(1, sizeof *s);
    if (!s) { uit_shot_failed("out of memory"); return NULL; }
    s->w = (uint32_t)dw, s->h = (uint32_t)dh, s->pitch = (uint32_t)dw * 4, s->bgr = bgr;
    s->pq10 = pq, s->ui_nits = uit_hdr_value(UIT_HDR_UI);
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)s->pitch * s->h,
                             .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkMemoryRequirements mr;
    uint32_t mt = UINT32_MAX;
    void *map = NULL;
    if (vk.vkCreateBuffer(vkc.device, &bi, NULL, &s->buf) == VK_SUCCESS) {
        vk.vkGetBufferMemoryRequirements(vkc.device, s->buf, &mr);
        const VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        mt = memory_type(mr.memoryTypeBits, hv | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);   // cached: fast to read on the CPU
        if (mt == UINT32_MAX) mt = memory_type(mr.memoryTypeBits, hv);
    }
    if (mt != UINT32_MAX) {
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
        if (vk.vkAllocateMemory(vkc.device, &ai, NULL, &s->mem) != VK_SUCCESS) s->mem = VK_NULL_HANDLE;
    }
    if (!s->mem || vk.vkBindBufferMemory(vkc.device, s->buf, s->mem, 0) != VK_SUCCESS ||
        vk.vkMapMemory(vkc.device, s->mem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS) {
        vkp_shot_release(s);
        uit_shot_failed("no memory for the copy");
        return NULL;
    }
    s->px = map;
    barrier(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy r = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {dx, dy, 0}, {(uint32_t)dw, (uint32_t)dh, 1}};
    vk.vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->buf, 1, &r);
    barrier(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferMemoryBarrier hb = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .buffer = s->buf, .offset = 0, .size = VK_WHOLE_SIZE};
    vk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &hb, 0, NULL);
    return s;
}

int vkp_active(void) { return swapchain != VK_NULL_HANDLE || g_window != NULL; }

int vkp_out_acquire(uint32_t w, uint32_t h, VkImage *image) { return vkp_out_acquire_fmt(w, h, 0, image); }
static uint64_t g_given_up;   // finished frames never shown (mu)
static int pending_of(int drop) {   // [UIT 0579] fg_pace.h, with mu held
    fg_out f[OUTS];
    for (int i = 0; i < OUTS; i++) f[i] = (fg_out){g_out[i].state == 1, g_out[i].has_gen != 0 || totk_even_frames(), g_out[i].seq};   // [UIT 0591] kept: the next one is often handed over early
    return drop ? fg_drop(f, OUTS) : fg_next(f, OUTS);
}
static int pending_drop(void) { return pending_of(1); }
static int pending_next(void) { return pending_of(0); }
int vkp_out_acquire_fmt(uint32_t w, uint32_t h, int f16, VkImage *image) {
    pthread_mutex_lock(&mu);
    int pick = -1;
    for (int i = 0; i < outs_n() && pick < 0; i++) if (g_out[i].state == 0) pick = i;
    if (pick < 0)   // none free: overwrite the oldest pending one (it was never shown; newer frames win)
        for (int i = 0; i < OUTS; i++) if (g_out[i].state == 1 && (pick < 0 || g_out[i].seq < g_out[pick].seq)) pick = i;
    if (pick >= 0 && g_out[pick].state == 1) g_given_up++;
    if (pick >= 0) g_out[pick].state = 3;   // being written
    if (pick >= 0 && pick == g_last_out) g_last_out = -1;   // its picture is going: a repaint has none to show
    pthread_mutex_unlock(&mu);
    if (pick < 0) return -1;
    out_t *o = &g_out[pick];
    if (o->img && (o->w != w || o->h != h || o->f16 != f16)) {   // free: no present work uses it
        vk.vkDestroyImage(vkc.device, o->img, NULL);
        vk.vkFreeMemory(vkc.device, o->mem, NULL);
        o->img = VK_NULL_HANDLE;
        if (o->gen) { vk.vkDestroyImage(vkc.device, o->gen, NULL); vk.vkFreeMemory(vkc.device, o->gen_mem, NULL); o->gen = VK_NULL_HANDLE; }   // [UIT 0574]
    }
    o->has_gen = 0;
    if (!o->img) {
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = f16 ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B8G8R8A8_UNORM,
            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,   // SAMPLED: FSR
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        VkMemoryRequirements req;
        if (!vk_check(vk.vkCreateImage(vkc.device, &ci, NULL, &o->img), "output image")) goto fail;
        vk.vkGetImageMemoryRequirements(vkc.device, o->img, &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                   .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        if (!vk_check(vk.vkAllocateMemory(vkc.device, &ai, NULL, &o->mem), "output memory")) {
            vk.vkDestroyImage(vkc.device, o->img, NULL);
            o->img = VK_NULL_HANDLE;
            goto fail;
        }
        vk.vkBindImageMemory(vkc.device, o->img, o->mem, 0);
        o->w = w; o->h = h; o->f16 = f16;
    }
    *image = o->img;
    return pick;
fail:
    pthread_mutex_lock(&mu);
    o->state = 0;
    pthread_mutex_unlock(&mu);
    return -1;
}

int vkp_out_gen(int slot, VkImage *image) {   // [UIT 0574]
    out_t *o = &g_out[slot];
    static int failed;
    if (!o->gen && !failed) {
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM,
            .extent = {o->w, o->h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
        if (vk.vkCreateImage(vkc.device, &ci, NULL, &o->gen) == VK_SUCCESS) {
            VkMemoryRequirements req;
            vk.vkGetImageMemoryRequirements(vkc.device, o->gen, &req);
            VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                       .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
            if (vk.vkAllocateMemory(vkc.device, &ai, NULL, &o->gen_mem) == VK_SUCCESS) vk.vkBindImageMemory(vkc.device, o->gen, o->gen_mem, 0);
            else { vk.vkDestroyImage(vkc.device, o->gen, NULL); o->gen = VK_NULL_HANDLE; }
        } else o->gen = VK_NULL_HANDLE;
        if (!o->gen) { failed = 1; LOG("[UIT 0574] no video memory for the generated pictures: frame generation off for this run"); }
    }
    *image = o->gen;
    return o->gen != VK_NULL_HANDLE;
}
void vkp_out_gen_made(int slot) { g_out[slot].has_gen = 1; }

void vkp_out_ready(int slot, VkSemaphore timeline, uint64_t value, const int crop[4], uint64_t frame) {
    pthread_mutex_lock(&mu);
    out_t *o = &g_out[slot];
    o->timeline = timeline; o->value = value; o->seq = ++g_out_seq; o->state = 1; o->frame = frame;
    if (crop) memcpy(o->crop, crop, sizeof o->crop); else memset(o->crop, 0, sizeof o->crop);
    for (int d; (d = pending_drop()) >= 0;) { g_out[d].state = 0; g_given_up++; }   // older pending frames are never shown (one is, with a generated picture)
    frames_in++;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
}

// One window frame: the newest game frame (out, may be NULL: the cycling colour) fitted with its aspect ratio.
static uint64_t g_pt[2][4];   // [UIT 0579] where present_one's time goes, ns: waiting for its slot, for a screen image, handing over, the GPU; [1]: the generated picture's
static uint64_t g_pmax[4];   // [UIT 0591] the longest of each
static void pt_add(uint64_t *pt, int k, uint64_t v) { pt[k] += v; if (v > g_pmax[k]) g_pmax[k] = v; }
static int present_one(uint64_t n, unsigned slot, out_t *out) {
    uint64_t *pt = g_pt[out && out->has_gen == 2], p0 = plat_now_ns(), p1, p2;
    if (atomic_exchange(&resized, 0) || !swapchain) {
        vk.vkWaitForFences(vkc.device, FRAMES, in_flight, VK_TRUE, UINT64_MAX);   // the present thread's own work only
        destroy_swapchain();
        if (!create_swapchain()) return 0;
    }
    vk.vkWaitForFences(vkc.device, 1, &in_flight[slot], VK_TRUE, UINT64_MAX);
    p1 = plat_now_ns(); pt_add(pt, 0, p1 - p0);
    uint32_t idx;
    VkResult r = vk.vkAcquireNextImageKHR(vkc.device, swapchain, UINT64_MAX, image_ready[slot], VK_NULL_HANDLE, &idx);
    p2 = plat_now_ns(); pt_add(pt, 1, p2 - p1);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { atomic_store(&resized, 1); return 0; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { vk_check(r, "vkAcquireNextImageKHR"); return 0; }
    vk.vkResetFences(vkc.device, 1, &in_flight[slot]);
    VkCommandBuffer cb = cmd[slot];
    vk.vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vk.vkBeginCommandBuffer(cb, &bi);
    barrier(cb, images[idx], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkClearColorValue c = out ? (VkClearColorValue){{0, 0, 0, 1}} : frame_colour(n);   // bars around the game picture
    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk.vkCmdClearColorImage(cb, images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &range);
    VkpShot *shot = NULL;   // [UIT 0346]
    if (out) {
        // source rectangle: the game's crop (NVN WindowCrop; 0 size = the whole texture)
        int sx = out->crop[0], sy = out->crop[1], sw = out->crop[2], sh = out->crop[3];
        if (sw <= 0 || sh <= 0 || sx + sw > (int)out->w || sy + sh > (int)out->h) { sx = sy = 0; sw = (int)out->w; sh = (int)out->h; }
        // the shown shape: the picture's own, or TOTK_ASPECT's (the camera then sees wider and the 16:9 canvas is
        // widened back over the window)
        double aw = sw, ah = sh, pa = uit_present_aspect();
        if (pa > 0) aw = ah * pa;
        double scale = (double)extent.width / aw < (double)extent.height / ah ? (double)extent.width / aw : (double)extent.height / ah;
        int dw = (int)(aw * scale + 0.5), dh = (int)(ah * scale + 0.5), dx = ((int)extent.width - dw) / 2, dy = ((int)extent.height - dh) / 2;
        barrier(cb, images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        // enlarged: FSR 1 when on (present_fsr.c), else (or when it is unavailable) a bilinear blit
        int src_rect[4] = {sx, sy, sw, sh};
        // [UIT 0488] a colour profile: adjusted from this copy into an image of present_color.c's own, which then
        // stands in for the frame (the game's images are never changed; the overlay below is not adjusted)
        VkImage pic = out->img;
        VkFormat pic_fmt = VK_FORMAT_B8G8R8A8_UNORM;
        VkImage graded = VK_NULL_HANDLE;
        int draw = 1;
        if (hdr_sc) {   // [UIT 0492] HDR10: encoded (the colour profile in linear light there) into RGBA16F PQ values
            graded = vkp_hdr_encode(cb, out->img, out->f16 ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B8G8R8A8_UNORM, src_rect);
            draw = graded != VK_NULL_HANDLE;   // none: black this once (8-bit values in a PQ swapchain would be far too bright)
            if (vkp_hdr_failed()) atomic_store(&resized, 1);   // and an SDR swapchain from the next frame (create_swapchain)
            if (graded) pic_fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
        } else if (out->f16) draw = 0;   // (cannot happen: the replayer gives a float frame only with HDR10 on)
        else graded = vkp_color_record(cb, out->img, src_rect);
        if (graded && pic_fmt != VK_FORMAT_R16G16B16A16_SFLOAT) pic_fmt = VK_FORMAT_R8G8B8A8_UNORM;
        if (graded) {
            pic = graded;
            src_rect[0] = src_rect[1] = 0, sx = sy = 0;
        }
        if (draw && !vkp_fsr_record(cb, pic, pic_fmt, src_rect, images[idx], dx, dy, dw, dh)) {
            VkImageBlit b = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{sx, sy, 0}, {sx + sw, sy + sh, 1}},
                             {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{dx, dy, 0}, {dx + dw, dy + dh, 1}}};
            vk.vkCmdBlitImage(cb, pic, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              1, &b, VK_FILTER_LINEAR);
        }
        // [UIT 0346] a screenshot: the picture as shown, before the overlay (one load a frame when none is asked for)
        if (out->has_gen != 2 && atomic_load_explicit(&shot_req, memory_order_relaxed) && atomic_exchange(&shot_req, 0))
            shot = shot_record(cb, images[idx], dx, dy, dw, dh);
    }
    // [UIT 0172] the in-game overlay over the finished picture (overlay_vk.c); while it is closed this load is all it costs
    if (!atomic_load_explicit(&g_uit_ov_visible, memory_order_relaxed) ||
        !(hdr_sc ? vkp_hdr_overlay(cb, images[idx], idx, format, extent, slot, in_flight, FRAMES)   // [UIT 0492] blended at the HUD brightness
                 : ovk_record(cb, images[idx], idx, format, extent, slot, in_flight, FRAMES))) {
        if (hdr_sc && vkp_hdr_failed()) atomic_store(&resized, 1);   // [UIT 0492] no HDR blend: SDR from the next frame

        barrier(cb, images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_ACCESS_TRANSFER_WRITE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    }
    vk.vkEndCommandBuffer(cb);
    // wait for the swapchain image and, with a game frame, for the replayer's copy into the output image
    VkSemaphoreSubmitInfo waits[2] = {
        {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = image_ready[slot], .stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT},
        {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = out ? out->timeline : VK_NULL_HANDLE, .value = out ? out->value : 0,
         .stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT}};   // compute: FSR reads it
    VkSemaphoreSubmitInfo sig = {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = render_done[idx],
                                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkCommandBufferSubmitInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = out ? 2u : 1u, .pWaitSemaphoreInfos = waits,
                        .commandBufferInfoCount = 1, .pCommandBufferInfos = &cbi, .signalSemaphoreInfoCount = 1,
                        .pSignalSemaphoreInfos = &sig};
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
                           .pWaitSemaphores = &render_done[idx], .swapchainCount = 1, .pSwapchains = &swapchain,
                           .pImageIndices = &idx};
    uint64_t lat_id = vk_latency_present_begin(out ? out->frame : 0);   // [UIT 0490] [UIT 0545] the id of the game frame in the picture (0: none)
    VkPresentIdKHR pid = {VK_STRUCTURE_TYPE_PRESENT_ID_KHR, .swapchainCount = 1, .pPresentIds = &lat_id};
    if (lat_id) pi.pNext = &pid;
    VkLatencySubmissionPresentIdNV lat_sub;   // [UIT 0547] this submit (scaling, overlay) is the same frame's
    si.pNext = vk_latency_present_tag(lat_id, &lat_sub, si.pNext);
    vk_pqueue_lock();   // [UIT 0248] a queue of its own (TOTK_VK_PRESENT_QUEUE), else the replayer's (it submits on the same queue)
    VkResult s = vk.vkQueueSubmit2(vkc.pqueue, 1, &si, in_flight[slot]);
    r = s == VK_SUCCESS ? vk.vkQueuePresentKHR(vkc.pqueue, &pi) : s;
    vk_pqueue_unlock();
    vk_latency_present_end(lat_id);
    p1 = plat_now_ns(); pt_add(pt, 2, p1 - p2);
    if (!vk_check(s, "vkQueueSubmit2")) {
        if (shot) { vkp_shot_release(shot); uit_shot_failed("the frame was not submitted"); }
        return 0;
    }
    // the output image (and FSR's images, present_fsr.c) are free again after this -- also when the present failed
    if (out) vk.vkWaitForFences(vkc.device, 1, &in_flight[slot], VK_TRUE, UINT64_MAX);
    pt_add(pt, 3, plat_now_ns() - p1);
    if (shot) uit_shot_ready(shot);   // copied (the fence above): a thread of its own writes the PNG
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) atomic_store(&resized, 1);
    else if (r != VK_SUCCESS) { vk_check(r, "vkQueuePresentKHR"); return 0; }
    atomic_fetch_add(&presented, 1);
    return 1;
}

// [UIT 0574] Frame generation: the picture between the last frame and this one goes out first, as soon as the GPU has drawn it
// (present_one waits for that), and the frame itself half the usual time between generated pictures later. Returns the next slot.
static _Atomic uint64_t g_gen_shown;
uint64_t vkp_generated(void) { return atomic_load(&g_gen_shown); }
static unsigned present_generated(uint64_t n, unsigned slot, out_t *o) {
    static fg_pace pace;
    static uint64_t t0, n0, l0;
    out_t between = *o;
    between.img = o->gen; between.frame = 0; between.has_gen = 2;   // (frame 0: not one of the game's, for the low latency markers)
    // [UIT 0579] first the GPU finishes the frame. The frame comes here when its work was handed over, up to a whole frame before it
    // is done: timed from then, the generated picture and the game's own could reach the screen together, and both held a
    // screen image while they waited, which kept the next pair waiting for one (57 of 60 frames a second had their pair)
    static double gpu_ms, pres_ms, pres_max;
    uint64_t a0 = plat_now_ns();
    if (o->timeline) {
        VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &o->timeline, .pValues = &o->value};
        vk.vkWaitSemaphores(vkc.device, &wi, 100000000ull);
    }
    uint64_t a1 = plat_now_ns();
    if (!present_one(n, slot, &between)) return slot;
    uint64_t a2 = plat_now_ns();
    gpu_ms += (double)(a1 - a0) / 1e6; pres_ms += (double)(a2 - a1) / 1e6;
    if ((double)(a2 - a1) / 1e6 > pres_max) pres_max = (double)(a2 - a1) / 1e6;
    pthread_mutex_lock(&mu);
    int waiting = pending_next() >= 0;   // [UIT 0579]
    uint64_t lost = g_given_up;
    pthread_mutex_unlock(&mu);
    uint64_t now = plat_now_ns(), due = fg_pace_gen(&pace, now, o->seq, waiting), shown = atomic_fetch_add(&g_gen_shown, 1) + 1;
    if (due > now) plat_sleep_until_ns(due);
    if (!t0) { t0 = now; n0 = shown; l0 = lost; }
    else if (now - t0 >= 10000000000ull) {
        LOG("[UIT 0574] frame generation: %.1f pictures a second shown, %.1f of them drawn by the game; %llu frames in %.0f s finished too close together to be shown; waits a frame: the GPU %.2f ms, the screen %.2f ms (longest %.1f)", 2e9 * (double)(shown - n0) / (double)(now - t0),
            1e9 * (double)(shown - n0) / (double)(now - t0), (unsigned long long)(lost - l0), (double)(now - t0) / 1e9,
            gpu_ms / (double)(shown - n0 ? shown - n0 : 1), pres_ms / (double)(shown - n0 ? shown - n0 : 1), pres_max);
        gpu_ms = pres_ms = pres_max = 0;
        double k = 1e-6 / (double)(shown - n0 ? shown - n0 : 1);
        LOG("[UIT 0579]   ms a picture (generated / the game's): its slot %.2f / %.2f, a screen image %.2f / %.2f, handing over %.2f / %.2f, the GPU's copy %.2f / %.2f",
            (double)g_pt[1][0] * k, (double)g_pt[0][0] * k, (double)g_pt[1][1] * k, (double)g_pt[0][1] * k, (double)g_pt[1][2] * k, (double)g_pt[0][2] * k,
            (double)g_pt[1][3] * k, (double)g_pt[0][3] * k);
        memset(g_pt, 0, sizeof g_pt);
        t0 = now; n0 = shown; l0 = lost;
    }
    return (slot + 1) % FRAMES;
}

// [UIT 0591] Even frame timing: waits until the GPU has finished the frame, then until its turn (even_pace.h).
static void present_even(const out_t *o) {
    static even_pace pace;
    static uint64_t t0, last_ready, last_sent;
    static unsigned n, un_ready, un_sent;
    static double avg, wait_ms, wait_max, back_max, ch_ready, ch_sent, la, lb;
    static uint64_t back, gaps, timeouts;
    int on = totk_even_frames();
    uint64_t in = plat_now_ns();
    if (back && (double)(in - back) / 1e6 > back_max) back_max = (double)(in - back) / 1e6;   // the longest from one frame's turn to the next frame
    if (on && o->timeline) {
        VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &o->timeline, .pValues = &o->value};
        timeouts += vk.vkWaitSemaphores(vkc.device, &wi, 100000000ull) != VK_SUCCESS;
    }
    uint64_t now = plat_now_ns(), sent = now;
    wait_ms += (double)(now - in) / 1e6;
    if ((double)(now - in) / 1e6 > wait_max) wait_max = (double)(now - in) / 1e6;
    if (on) {
        uint64_t due = even_pace_due(&pace, now, o->seq);
        if (due > now) { plat_sleep_until_ns(due); sent = plat_now_ns(); }
    } else pace.ready = 0;
    if (last_ready && now - last_ready < 100000000ull) {   // the log line: how even they were finished, and sent
        double a = (double)(now - last_ready), b = (double)(sent - last_sent);
        if (la > 0) ch_ready += fabs(a - la) / 1e6, ch_sent += fabs(b - lb) / 1e6;
        la = a; lb = b;
        avg = avg > 0 ? avg + (a - avg) * 0.02 : a;
        n++; un_ready += a > avg * 1.25 || a < avg * 0.75; un_sent += b > avg * 1.25 || b < avg * 0.75;
    } else { avg = la = 0; gaps++; }
    back = sent; last_ready = now; last_sent = sent;
    if (!t0) t0 = now;
    else if (now - t0 >= 10000000000ull) {
        LOG("[UIT 0591]   waits for the GPU: %.2f ms a frame, longest %.1f, given up %llu; longest until the next frame came %.1f ms; %llu gaps over 100 ms; %llu frames never shown so far",
            n + gaps ? wait_ms / (double)(n + gaps) : 0, wait_max, (unsigned long long)timeouts, back_max, (unsigned long long)gaps, (unsigned long long)g_given_up);
        {   double k = 1e-6 / (double)(n + gaps ? n + gaps : 1);
            LOG("[UIT 0591]   ms a frame: its slot %.2f, a screen image %.2f, handing over %.2f, the GPU's copy %.2f; longest %.1f / %.1f / %.1f / %.1f",
                (double)g_pt[0][0] * k, (double)g_pt[0][1] * k, (double)g_pt[0][2] * k, (double)g_pt[0][3] * k, (double)g_pmax[0] / 1e6, (double)g_pmax[1] / 1e6, (double)g_pmax[2] / 1e6, (double)g_pmax[3] / 1e6);
            memset(g_pt[0], 0, sizeof g_pt[0]); memset(g_pmax, 0, sizeof g_pmax); }
        wait_ms = wait_max = back_max = 0; gaps = timeouts = 0;
        if (n) LOG("[UIT 0591] even frame timing %s: %.1f frames a second; more than a quarter off the pace: %.1f%% as the GPU finished them, %.1f%% as sent to the screen; kept %.2f ms on average, %.1f%% came too late to even out; from one frame to the next the time changes by %.2f ms as finished, %.2f as sent",
                   on ? "on" : "off", 1e9 * n / (double)(now - t0), 100.0 * un_ready / n, 100.0 * un_sent / n, pace.n ? pace.sum_keep / (double)pace.n / 1e6 : 0,
                   pace.n ? 100.0 * (double)pace.late / (double)pace.n : 0, ch_ready / n, ch_sent / n);
        ch_ready = ch_sent = 0;
        t0 = now; n = un_ready = un_sent = 0; pace.sum_keep = 0; pace.n = pace.late = 0;
    }
}

static void *present_thread(void *unused) {
    (void)unused;
    { int plat_thread_game(void); plat_thread_game(); }   // [UIT 0089] TOTK_HYBRID_PLACEMENT: performance cores (hybrid CPUs)
    uint64_t shown = 0, repainted = 0;
    unsigned slot = 0;
    for (;;) {
        pthread_mutex_lock(&mu);
        while (frames_in == shown && repaints == repainted && pending_next() < 0) pthread_cond_wait(&cv, &mu);
        int fresh = frames_in != shown;
        shown = frames_in;   // frames that came while the last one was shown are skipped: only the newest counts (vkp_out_ready)
        repainted = repaints;
        int pick = pending_next();   // [UIT 0579]
        if (pick >= 0) fresh = 1;
        if (pick < 0 && !fresh && g_last_out >= 0 && g_out[g_last_out].state == 0) pick = g_last_out;   // a repaint
        if (pick >= 0) { g_out[pick].state = 2; g_last_out = pick; }
        pthread_mutex_unlock(&mu);
        if (pick >= 0 && fresh && g_out[pick].has_gen) slot = present_generated(shown, slot, &g_out[pick]);   // [UIT 0574]
        else if (pick >= 0 && fresh) present_even(&g_out[pick]);
        // [UIT 0576] TOTK_FG_TEST=1 (a test): only the generated pictures, to look at them
        static int only = -1;
        if (only < 0) { const char *e = getenv("TOTK_FG_TEST"); only = e && e[0] == '1'; }
        if (only && pick >= 0 && fresh && g_out[pick].has_gen) ;
        else if (present_one(shown, slot, pick >= 0 ? &g_out[pick] : NULL)) slot = (slot + 1) % FRAMES;
        if (pick >= 0) {
            pthread_mutex_lock(&mu);
            g_out[pick].state = 0;
            pthread_mutex_unlock(&mu);
        }
    }
    return NULL;
}

int vkp_init(SDL_Window *window) {
    g_window = window;
    if (!vk_init(window) || !vkc.surface || !create_present_objects()) return 0;
    if (!create_swapchain()) LOG("window has no area yet; swapchain deferred");
    pthread_t t;
    if (pthread_create(&t, NULL, present_thread, NULL)) { LOG("present thread"); return 0; }
    return 1;
}

void vkp_frame(void) {
    pthread_mutex_lock(&mu);
    frames_in++;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
}

void vkp_repaint(void) {
    pthread_mutex_lock(&mu);
    repaints++;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mu);
}

void vkp_resized(void) { atomic_store(&resized, 1); }
uint64_t vkp_presented(void) { return atomic_load(&presented); }
uint64_t vkp_frames(void) {
    pthread_mutex_lock(&mu);
    uint64_t n = frames_in;
    pthread_mutex_unlock(&mu);
    return n;
}
