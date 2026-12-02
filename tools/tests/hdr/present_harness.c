// [UIT 0492] src/vk/present_hdr.c itself on a Vulkan device (a software one is enough; tools/tests/test_hdr_present.py):
// the encode of a float frame and of an 8-bit one, the blit into an A2B10G10R10 image standing for the HDR10
// swapchain, the overlay drawn into the 8-bit image and blended over at the HUD brightness, the readback and the F12
// conversion to sRGB, the colour profile, the format choice, and the decision failing closed without an HDR display.
// overlay_vk.c is stood in for (ovk_record_to below writes a known overlay); present_color.c is the real one.
//   present_harness            the frames
//   present_harness decide     TOTK_HDR=1 without a window: uit_hdr_on() must be 0
#include "vk.h"
#include "present_hdr.h"
#include "present_color.h"
#include "overlay_vk.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *);
VkFunctions vk;
VkContext vkc;
int vk_check(VkResult r, const char *what) {
    if (r != VK_SUCCESS) printf("  vk: %s: %d\n", what, (int)r);
    return r == VK_SUCCESS;
}
static PFN_vkFreeCommandBuffers p_free_cb;
static int fails;
#define CHECK(x, ...) do { if (!(x)) { fails++; printf("FAIL %d: %s: ", __LINE__, #x); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define VK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("%s: %d\n", #x, r_); exit(2); } } while (0)

static void load(void) {
#define L0(f) vk.f = (PFN_##f)vkGetInstanceProcAddr(NULL, #f);
    VK_FN_GLOBAL(L0)
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    const char *iext[1] = {VK_KHR_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app, .enabledExtensionCount = 1, .ppEnabledExtensionNames = iext};
    VK(vk.vkCreateInstance(&ici, NULL, &vkc.instance));
#define L1(f) vk.f = (PFN_##f)vkGetInstanceProcAddr(vkc.instance, #f);
    VK_FN_INSTANCE(L1)
    uint32_t n = 1;
    vk.vkEnumeratePhysicalDevices(vkc.instance, &n, &vkc.gpu);
    if (!n) { printf("no Vulkan device\n"); exit(77); }
    vk.vkGetPhysicalDeviceProperties(vkc.gpu, &vkc.props);
    printf("device: %s\n", vkc.props.deviceName);
    vk.vkGetPhysicalDeviceMemoryProperties(vkc.gpu, &vkc.memory);
    uint32_t nq = 8; VkQueueFamilyProperties qp[8];
    vk.vkGetPhysicalDeviceQueueFamilyProperties(vkc.gpu, &nq, qp);
    for (vkc.family = 0; vkc.family < nq && !(qp[vkc.family].queueFlags & VK_QUEUE_GRAPHICS_BIT); vkc.family++) {}
    float pri = 1;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = vkc.family, .queueCount = 1, .pQueuePriorities = &pri};
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = VK_TRUE, .synchronization2 = VK_TRUE};
    const char *dext[1] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};   // PRESENT_SRC_KHR, as the game's device has it
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f13, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi,
                              .enabledExtensionCount = 1, .ppEnabledExtensionNames = dext};
    VK(vk.vkCreateDevice(vkc.gpu, &dci, NULL, &vkc.device));
#define L2(f) vk.f = (PFN_##f)vk.vkGetDeviceProcAddr(vkc.device, #f);
    VK_FN_DEVICE(L2)
    p_free_cb = (PFN_vkFreeCommandBuffers)vk.vkGetDeviceProcAddr(vkc.device, "vkFreeCommandBuffers");
    vk.vkGetDeviceQueue(vkc.device, vkc.family, 0, &vkc.queue);
}

static VkCommandPool pool;
static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags f) {
    for (uint32_t i = 0; i < vkc.memory.memoryTypeCount; i++) if ((bits >> i & 1) && (vkc.memory.memoryTypes[i].propertyFlags & f) == f) return i;
    exit(3);
}
typedef struct { VkImage img; VkDeviceMemory mem; VkFormat fmt; uint32_t w, h; } Img;
static Img image(uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags u) {
    Img m = {.fmt = fmt, .w = w, .h = h};
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = {w, h, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = 1, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = u | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VK(vk.vkCreateImage(vkc.device, &ci, NULL, &m.img));
    VkMemoryRequirements r; vk.vkGetImageMemoryRequirements(vkc.device, m.img, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = memtype(r.memoryTypeBits, 0)};
    VK(vk.vkAllocateMemory(vkc.device, &ai, NULL, &m.mem)); VK(vk.vkBindImageMemory(vkc.device, m.img, m.mem, 0));
    return m;
}
typedef struct { VkBuffer b; VkDeviceMemory m; void *p; } Buf;
static Buf buffer(VkDeviceSize n) {
    Buf b;
    VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VK(vk.vkCreateBuffer(vkc.device, &ci, NULL, &b.b));
    VkMemoryRequirements r; vk.vkGetBufferMemoryRequirements(vkc.device, b.b, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size,
        .memoryTypeIndex = memtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VK(vk.vkAllocateMemory(vkc.device, &ai, NULL, &b.m)); VK(vk.vkBindBufferMemory(vkc.device, b.b, b.m, 0));
    VK(vk.vkMapMemory(vkc.device, b.m, 0, VK_WHOLE_SIZE, 0, &b.p));
    return b;
}
static void free_buf(Buf *b) { vk.vkDestroyBuffer(vkc.device, b->b, NULL); vk.vkFreeMemory(vkc.device, b->m, NULL); }
static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = 0, .commandBufferCount = 1};
    VkCommandBuffer cb; VK(vk.vkAllocateCommandBuffers(vkc.device, &ai, &cb));
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; VK(vk.vkBeginCommandBuffer(cb, &bi)); return cb;
}
static VkFence g_fence;
static void submit(VkCommandBuffer cb) {
    VK(vk.vkEndCommandBuffer(cb));
    VkCommandBufferSubmitInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cbi};
    VK(vk.vkResetFences(vkc.device, 1, &g_fence));
    VK(vk.vkQueueSubmit2(vkc.queue, 1, &si, g_fence));
    VK(vk.vkWaitForFences(vkc.device, 1, &g_fence, VK_TRUE, UINT64_MAX));
    p_free_cb(vkc.device, pool, 1, &cb);
}
static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static size_t px_bytes(VkFormat f) { return f == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4; }
// -> TRANSFER_SRC_OPTIMAL, as the replayer leaves the present thread's output image
static void upload(Img *m, const void *data) {
    size_t n = (size_t)m->w * m->h * px_bytes(m->fmt);
    Buf b = buffer(n); memcpy(b.p, data, n);
    VkCommandBuffer cb = begin();
    barrier(cb, m->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {m->w, m->h, 1}};
    vk.vkCmdCopyBufferToImage(cb, b.b, m->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    barrier(cb, m->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    submit(cb);
    free_buf(&b);
}
static uint16_t f2h(float f) {   // normal range only (test values)
    if (f == 0) return 0;
    int e; float m = frexpf(fabsf(f), &e);
    int he = e + 14;
    uint32_t mant = (uint32_t)lroundf((m * 2 - 1) * 1024);
    if (mant == 1024) mant = 0, he++;
    return (uint16_t)((f < 0) << 15 | he << 10 | mant);
}

// ---- overlay_vk.c's stand-in: a known overlay. Columns 0..15 opaque white, 16..31 white at half coverage
// (premultiplied, as overlay_vk.c's blend leaves it over a clear 0), the rest empty.
static int g_ov_called;
static VkImageLayout g_ov_layout;
int ovk_record_to(VkCommandBuffer cb, VkImage img, uint32_t idx, VkFormat format, VkExtent2D size, unsigned slot,
                  const VkFence *fences, unsigned nfences, VkImageLayout final_layout) {
    (void)idx; (void)slot; (void)fences; (void)nfences;
    g_ov_called++; g_ov_layout = final_layout;
    if (format != VK_FORMAT_R8G8B8A8_UNORM) return 0;
    static Buf b;
    if (!b.b) {
        b = buffer((VkDeviceSize)size.width * size.height * 4);
        uint8_t *p = b.p;
        for (uint32_t y = 0; y < size.height; y++)
            for (uint32_t x = 0; x < size.width; x++) {
                uint8_t v = x < 16 ? 255 : x < 32 ? 128 : 0;
                memset(p + 4 * (y * size.width + x), v, 4);
            }
    }
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {size.width, size.height, 1}};
    vk.vkCmdCopyBufferToImage(cb, b.b, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    barrier(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, final_layout);
    return 1;
}

enum { W = 64, H = 8 };
static int code(double pq) { return (int)lround(pq * 1023.0); }
static int got_r(const uint32_t *px, int x, int y) { return (int)(px[y * W + x] & 1023); }

// one present: src (TRANSFER_SRC, format f) encoded, blitted 1:1 into the "swapchain", the overlay over it (ov)
static void present(Img *src, VkFormat f, Img *sc, int ov, uint32_t *out) {
    VkCommandBuffer cb = begin();
    barrier(cb, sc->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    int crop[4] = {0, 0, W, H};
    VkImage enc = vkp_hdr_encode(cb, src->img, f, crop);
    CHECK(enc != VK_NULL_HANDLE, "encode recorded");
    VkImageBlit b = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {W, H, 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {W, H, 1}}};
    vk.vkCmdBlitImage(cb, enc, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_NEAREST);
    VkImageLayout at = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if (ov) {
        int r = vkp_hdr_overlay(cb, sc->img, 0, sc->fmt, (VkExtent2D){W, H}, 0, &g_fence, 1);
        CHECK(r == 1 && g_ov_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "overlay blended (r %d)", r);
        if (r) at = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    Buf rb = buffer(W * H * 4);
    barrier(cb, sc->img, at, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
    vk.vkCmdCopyImageToBuffer(cb, sc->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.b, 1, &c);
    submit(cb);
    memcpy(out, rb.p, W * H * 4);
    free_buf(&rb);
}

static double lin_of(int x) { return x < 40 ? 0.02 * (x - 32 + 1) : 0.25 * (x - 39); }   // 0.02..0.16, then 0.25..6 (above the HUD's white)

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "decide")) {   // TOTK_HDR=1, no window: fail closed
        setenv("TOTK_HDR", "1", 1);
        load();
        CHECK(uit_hdr_wanted() == 1, "TOTK_HDR=1 read");
        CHECK(uit_hdr_on() == 0, "no surface / no colour-space extension: SDR");
        vkc.has_colorspace = 1;   // decided once: still SDR
        CHECK(uit_hdr_on() == 0, "the decision holds for the run");
        printf(fails ? "%d failed\n" : "decision: TOTK_HDR=1 without an HDR10 surface stays SDR (and stays so)\n", fails);
        return fails ? 1 : 0;
    }
    load();
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = vkc.family};
    VK(vk.vkCreateCommandPool(vkc.device, &pci, NULL, &pool));
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    VK(vk.vkCreateFence(vkc.device, &fi, NULL, &g_fence));
    CHECK(uit_hdr_wanted() == 0 && uit_hdr_on() == 0, "TOTK_HDR unset: off");

    // the format choice
    VkSurfaceFormatKHR sdr[2] = {{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}, {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};
    VkSurfaceFormatKHR hdr[3] = {sdr[0], {VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT}, {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT}};
    VkSurfaceFormatKHR got;
    CHECK(!vkp_hdr_pick_format(sdr, 2, &got), "SDR formats only (a 10-bit SDR one too): none");
    CHECK(vkp_hdr_pick_format(hdr, 3, &got) && got.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32, "A2B10G10R10 HDR10 preferred");
    CHECK(vkp_hdr_pick_format(hdr, 2, &got) && got.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32, "A2R10G10B10 HDR10 when alone");

    double ui = uit_hdr_value(UIT_HDR_UI), peak = uit_hdr_value(UIT_HDR_PEAK);
    CHECK(ui == 203 && peak == 1000, "defaults %g %g", ui, peak);
    Img sc = image(W, H, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    static uint32_t px[W * H];
    // ---- 1: the game's float frame: grey levels, a red, values above the HUD's white; overlay over the left half
    {
        Img src = image(W, H, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT);
        static uint16_t f[W * H * 4];
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                double l = x < 32 ? 0.5 : lin_of(x);
                float c[4] = {(float)l, (float)(y == 1 ? 0 : l), (float)(y == 1 ? 0 : l), 1};
                for (int k = 0; k < 4; k++) f[4 * (y * W + x) + k] = f2h(c[k]);
            }
        upload(&src, f);
        present(&src, VK_FORMAT_R16G16B16A16_SFLOAT, &sc, 1, px);
        int worst = 0;
        for (int x = 32; x < W; x++)
            for (int y = 0; y < 2; y++) {
                double in[3] = {lin_of(x), y ? 0 : lin_of(x), y ? 0 : lin_of(x)}, o[3];
                uit_hdr_encode_px(in, 0, ui, peak, NULL, NULL, o);
                int d = abs(got_r(px, x, y) - code(o[0]));
                if (d > worst) worst = d;
            }
        CHECK(worst <= 1, "float frame: worst 10-bit code difference %d", worst);
        double w203[3] = {1, 1, 1}, top[3] = {6, 6, 6}, o[3], o2[3];
        uit_hdr_encode_px(w203, 0, ui, peak, NULL, NULL, o);
        uit_hdr_encode_px(top, 0, ui, peak, NULL, NULL, o2);
        CHECK(code(o2[0]) == 769, "6x the HUD's white capped at the 1000-nit peak: %d", code(o2[0]));
        CHECK(got_r(px, 8, 0) == 594 && got_r(px, 8, 0) == (int)(px[8] >> 10 & 1023), "opaque overlay white at 203 nits: %d", got_r(px, 8, 0));
        double half[3] = {0.5, 0.5, 0.5};
        uit_hdr_encode_px(half, 0, ui, peak, NULL, NULL, o);
        int want = (int)lround((0.502 * 594 + 0.498 * code(o[0])));   // blended in PQ values (alpha 128/255)
        CHECK(abs(got_r(px, 20, 0) - want) <= 2, "half-covered overlay pixel %d, want %d", got_r(px, 20, 0), want);
        double red[3] = {0.5, 0, 0};
        uit_hdr_encode_px(red, 0, ui, peak, NULL, NULL, o);
        int want_r = (int)lround((0.502 * 594 + 0.498 * code(o[0])));
        CHECK(abs(got_r(px, 28, 1) - want_r) <= 2, "half-covered over red: red %d, want %d", got_r(px, 28, 1), want_r);
        printf("frame 1 float frame: %d pixels within %d code of hdr_math.h; overlay white %d (203 nits), half cover %d; peak cap 769\n",
               2 * (W - 32), worst, got_r(px, 8, 0), got_r(px, 20, 0));
        // the F12 conversion of what was read back
        static uint8_t s8[W * H * 4];
        uit_hdr_to_srgb8((const uint8_t *)px, s8, W * H, 0, ui);
        CHECK(s8[4 * 8] == 255 && s8[4 * 8 + 3] == 255, "screenshot: the overlay's white -> 255 (%d)", s8[4 * 8]);
        int g = s8[4 * 36];   // linear 0.10 -> sRGB 89
        CHECK(abs(g - (int)lround(uit_srgb_encode(0.10) * 255)) <= 2, "screenshot: linear 0.10 -> %d", g);
        CHECK(s8[4 * 63] == 255, "screenshot: above the HUD's white clips to 255");
        CHECK(s8[4 * (W + 36) + 1] <= 2 && s8[4 * (W + 36) + 2] <= 2, "screenshot: red row keeps no green/blue (%d %d)", s8[4 * (W + 36) + 1], s8[4 * (W + 36) + 2]);
        printf("        F12: overlay white 255, linear 0.10 -> %d (sRGB %ld), brighter clipped, red stays red\n", g, lround(uit_srgb_encode(0.10) * 255));
    }
    // ---- 2: an 8-bit frame (menu, movie): sRGB bytes at the HUD's white; no overlay
    {
        Img src = image(W, H, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT);
        static uint8_t b8[W * H * 4];
        for (int i = 0; i < W * H; i++) { uint8_t v = (uint8_t)(i % W * 4); b8[4 * i] = b8[4 * i + 1] = b8[4 * i + 2] = v; b8[4 * i + 3] = 255; }
        b8[0] = b8[1] = b8[2] = 255;
        upload(&src, b8);
        int calls = g_ov_called;
        present(&src, VK_FORMAT_B8G8R8A8_UNORM, &sc, 0, px);
        CHECK(g_ov_called == calls, "no overlay asked: none drawn");
        CHECK(got_r(px, 0, 0) == 594, "8-bit white -> 203 nits: %d", got_r(px, 0, 0));
        int worst = 0;
        for (int x = 1; x < W; x++) {
            double in[3] = {x * 4 / 255.0, x * 4 / 255.0, x * 4 / 255.0}, o[3];
            uit_hdr_encode_px(in, 1, ui, peak, NULL, NULL, o);
            int d = abs(got_r(px, x, 0) - code(o[0]));
            if (d > worst) worst = d;
        }
        CHECK(worst <= 1, "8-bit ramp: worst %d", worst);
        static uint8_t s8[W * H * 4];
        uit_hdr_to_srgb8((const uint8_t *)px, s8, W * H, 0, ui);
        int rt = 0;
        for (int x = 1; x < W; x++) { int d = abs(s8[4 * x] - x * 4); if (d > rt) rt = d; }
        CHECK(rt <= 3, "8-bit -> HDR10 -> F12 round trip within 3/255: %d", rt);
        printf("frame 2 8-bit frame: white %d, ramp within %d code, F12 round trip within %d/255\n", got_r(px, 0, 0), worst, rt);
    }
    // ---- 3: the colour profile (Vivid) in linear light, and the live settings
    {
        Img src = image(W, H, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT);
        static uint16_t f[W * H * 4];
        for (int i = 0; i < W * H; i++) { double l = lin_of(32 + i % 32); uint16_t h = f2h((float)l); f[4 * i] = h; f[4 * i + 1] = f2h((float)(l * 0.5)); f[4 * i + 2] = f2h((float)(l * 0.25)); f[4 * i + 3] = f2h(1); }
        upload(&src, f);
        vkp_color_set_preset(1);   // vivid
        uit_hdr_set_value(UIT_HDR_UI, 300);
        uit_hdr_set_value(UIT_HDR_PEAK, 20000);   // clamped to 10000
        CHECK(uit_hdr_value(UIT_HDR_PEAK) == 10000, "peak clamped: %g", uit_hdr_value(UIT_HDR_PEAK));
        float adj[4], adj2[4];
        CHECK(vkp_color_consts_now(adj, adj2), "vivid has constants");
        present(&src, VK_FORMAT_R16G16B16A16_SFLOAT, &sc, 0, px);
        int worst = 0;
        for (int x = 0; x < 32; x++) {
            double l = lin_of(32 + x), in[3] = {l, l * 0.5, l * 0.25}, o[3];
            uit_hdr_encode_px(in, 0, 300, 10000, adj, adj2, o);
            int d = abs(got_r(px, x, 0) - code(o[0]));
            if (d > worst) worst = d;
        }
        CHECK(worst <= 2, "vivid in linear light: worst %d", worst);
        printf("frame 3 colour profile Vivid + HUD 300 nits + peak 10000 (clamped from 20000): within %d code of hdr_math.h\n", worst);
        vkp_color_set_preset(0);
    }
    printf(fails ? "%d failed\n" : "ok: present_hdr.c frames\n", fails);
    return fails ? 1 : 0;
}
