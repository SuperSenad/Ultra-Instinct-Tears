// [UIT 0574] src/vk/vk_fg.cpp on a real Vulkan device: a made-up scene (a textured wall the camera slides along, a square flying
// the other way in front of it, a HUD that stands still), eight frames of it, and the generated pictures against the true ones
// half way between. Runs on any GPU, or on Mesa's software one (llvmpipe). Built and run by run_framegen.sh. Writes
// framegen_{prev,gen,true,cur}.ppm with an argument (a folder).
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "vk_fg.h"
extern "C" {
int vk_init(SDL_Window *w);
int vk_check(VkResult r, const char *what);

extern const int main_render_res_patch = 1, main_output_res_patch = 0, main_shadow_patch = 0, main_aspect_patch = 0;
static uint64_t T = 1;
uint64_t runtime_now_ns(void) { return T; }
uint64_t vkb_fence_submitted(void) { return 0; }
uint64_t vkb_fence_completed(void) { return 0; }
void vkb_fence_wait(uint64_t, uint64_t) {}
int uit_hdr_on(void) { return 0; }
int uit_hdr_wanted(void) { return 0; }
void uit_logline(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); fputc('\n', stderr); }
}
enum { W = 640, H = 360, RW = 320, RH = 180, BG = 8, FG = -12 };   // BG, FG: output pixels a frame (4 and 6 scene pixels)
static VkCommandPool pool;
static VkCommandBuffer cb;
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags f) {
    for (uint32_t i = 0; i < vkc.memory.memoryTypeCount; i++) if (bits >> i & 1 && (vkc.memory.memoryTypes[i].propertyFlags & f) == f) return i;
    return 0;
}
struct Buf { VkBuffer b; VkDeviceMemory m; void *p; };
static Buf buf(size_t n) {
    Buf r;
    VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    ci.size = n, ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    vk.vkCreateBuffer(vkc.device, &ci, NULL, &r.b);
    VkMemoryRequirements mr; vk.vkGetBufferMemoryRequirements(vkc.device, r.b, &mr);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    vk.vkAllocateMemory(vkc.device, &ai, NULL, &r.m); vk.vkBindBufferMemory(vkc.device, r.b, r.m, 0);
    vk.vkMapMemory(vkc.device, r.m, 0, VK_WHOLE_SIZE, 0, &r.p);
    return r;
}
struct Im { VkImage i; VkImageView v; VkFormat f; uint32_t w, h; VkImageAspectFlags a; Buf up; };
static void layout(Im &m, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = from, b.newLayout = to, b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = m.i, b.subresourceRange = {m.a, 0, 1, 0, 1};
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; d.imageMemoryBarrierCount = 1, d.pImageMemoryBarriers = &b;
    vk.vkCmdPipelineBarrier2(cb, &d);
}
static Im image(uint32_t w, uint32_t h, VkFormat f, size_t px, bool depth = false) {
    Im m = {VK_NULL_HANDLE, VK_NULL_HANDLE, f, w, h, (VkImageAspectFlags)(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), buf(w * h * px)};
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D, ci.format = f, ci.extent = {w, h, 1}, ci.mipLevels = ci.arrayLayers = 1, ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    vk_check(vk.vkCreateImage(vkc.device, &ci, NULL, &m.i), "image");
    VkMemoryRequirements mr; vk.vkGetImageMemoryRequirements(vkc.device, m.i, &mr);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    VkDeviceMemory dm; vk.vkAllocateMemory(vkc.device, &ai, NULL, &dm); vk.vkBindImageMemory(vkc.device, m.i, dm, 0);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = m.i, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = f, vi.subresourceRange = {m.a, 0, 1, 0, 1};
    vk.vkCreateImageView(vkc.device, &vi, NULL, &m.v);
    return m;
}
static void upload(Im &m, bool first, VkImageLayout keep) {
    layout(m, first ? VK_IMAGE_LAYOUT_UNDEFINED : keep, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy r = {}; r.imageSubresource = {m.a, 0, 0, 1}, r.imageExtent = {m.w, m.h, 1};
    vk.vkCmdCopyBufferToImage(cb, m.up.b, m.i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    layout(m, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, keep);
}
// the wall: smooth waves and tiles, so that every part of it can be told from its neighbours
static void wall(double x, double y, float c[3]) {
    double t = fmod(floor(x / 32) * 7 + floor(y / 32) * 13, 5) / 5;
    c[0] = (float)(0.15 + 0.25 * t + 0.1 * sin(x * 0.11 + y * 0.05));
    c[1] = (float)(0.2 + 0.1 * sin(x * 0.07) * cos(y * 0.09) + 0.2 * (1 - t));
    c[2] = (float)(0.2 + 0.15 * sin(y * 0.13 + x * 0.03));
}
static bool in_square(double x, double y, double f) { double x0 = 400 + FG * f; return x >= x0 && x < x0 + 80 && y >= 140 && y < 220; }
static bool in_hud(int x, int y) { return x >= 24 && x < 104 && y >= 20 && y < 44; }
static float enc(float l) { return l <= 0.0031308f ? 12.92f * l : 1.055f * powf(l, 1 / 2.4f) - 0.055f; }
static void linear(int x, int y, double f, float c[3]) {
    if (in_square(x + 0.5, y + 0.5, f)) c[0] = 0.8f, c[1] = 0.3f + 0.3f * (((int)floor((x - FG * f) / 10) + y / 10) & 1), c[2] = 0.05f;
    else wall(x - BG * f, y, c);   // the wall moves right by BG a frame
}
static uint16_t half(float v) {
    _Float16 h = (_Float16)v; uint16_t u; memcpy(&u, &h, 2); return u;
}
static uint8_t byte(float l) { return (uint8_t)(enc(l) * 255 + 0.5f); }
static void truth(double f, std::vector<uint8_t> &o) {   // RGB
    o.resize(W * H * 3);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        float c[3]; linear(x, y, f, c);
        for (int k = 0; k < 3; k++) o[(y * W + x) * 3 + k] = in_hud(x, y) ? ((x / 4 + y / 4) & 1 ? 255 : 0) : byte(c[k]);
    }
}
static double mse(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int x0, int y0, int x1, int y1) {
    double s = 0; int n = 0;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) for (int k = 0; k < 3; k++, n++) { double d = a[(y * W + x) * 3 + k] - b[(y * W + x) * 3 + k]; s += d * d; }
    return s / n;
}
static double psnr(double m) { return m > 0 ? 10 * log10(255.0 * 255 / m) : 99; }
static void ppm(const char *dir, const char *n, const std::vector<uint8_t> &p) {
    char f[512]; snprintf(f, sizeof f, "%s/framegen_%s.ppm", dir, n);
    if (FILE *o = fopen(f, "wb")) { fprintf(o, "P6 %d %d 255\n", W, H); fwrite(p.data(), 1, p.size(), o); fclose(o); }
}
int main(int argc, char **argv) {
    setenv("TOTK_FRAME_GEN", "1", 1);
    if (!vk_init(NULL)) { puts("SKIP: no Vulkan 1.3 device"); return 77; }
    VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, vkc.family};
    vk.vkCreateCommandPool(vkc.device, &pi, NULL, &pool);
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    vk.vkAllocateCommandBuffers(vkc.device, &ai, &cb);
    Im depth = image(RW, RH, VK_FORMAT_D32_SFLOAT, 4, true), mv = image(RW, RH, VK_FORMAT_R16G16_SFLOAT, 4),
       pic = image(W, H, VK_FORMAT_R16G16B16A16_SFLOAT, 8), win = image(W, H, VK_FORMAT_B8G8R8A8_UNORM, 4);
    Buf back = buf(W * H * 4);
    const float nz = 0.1f, fz = 1000;
    auto dev = [&](float z) { return fz / (fz - nz) * (1 - nz / z); };
    int bad = 0, shown = 0;
    std::vector<uint8_t> prev, cur, mid, gen(W * H * 3);
    for (int f = 0; f < 10; f++) {
        for (int y = 0; y < RH; y++) for (int x = 0; x < RW; x++) {
            bool sq = in_square(x * 2 + 1, y * 2 + 1, f);
            ((float *)depth.up.p)[y * RW + x] = dev(sq ? 4.0f : 20.0f);
            uint16_t *m = (uint16_t *)mv.up.p + (y * RW + x) * 2;   // last frame's position minus this one's, scene pixels
            m[0] = half(-(sq ? FG : BG) / 2.0f), m[1] = 0;
        }
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            float c[3]; linear(x, y, f, c);
            uint16_t *p = (uint16_t *)pic.up.p + (y * W + x) * 4;
            for (int k = 0; k < 3; k++) p[k] = half(c[k]);
            p[3] = half(1);
        }
        prev = cur;
        truth(f, cur);
        for (int i = 0; i < W * H; i++) { uint8_t *p = (uint8_t *)win.up.p + i * 4; p[0] = cur[i * 3 + 2], p[1] = cur[i * 3 + 1], p[2] = cur[i * 3], p[3] = 255; }
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vk.vkResetCommandBuffer(cb, 0); vk.vkBeginCommandBuffer(cb, &bi);
        upload(depth, !f, VK_IMAGE_LAYOUT_GENERAL), upload(mv, !f, VK_IMAGE_LAYOUT_GENERAL);
        upload(pic, !f, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL), upload(win, !f, VK_IMAGE_LAYOUT_GENERAL);
        T += 16666667;
        FgScene s = {depth.i, mv.i, RW, RH, W, H, 0, 0, nz, fz, 0.9f, f == 0 || f == 6};
        if (!vk_fg_scene(cb, &s) || !vk_fg_hudless(cb, pic.i, pic.v, pic.f, W, H)) { puts("FAIL: the frame could not be prepared"); return 1; }
        VkImage out = vk_fg_generate(cb, win.i, win.f, W, H);
        vk_fg_end();
        if ((f == 0 || f == 6) != (out == VK_NULL_HANDLE)) printf("FAIL frame %d: %s\n", f, out ? "a picture right after a cut" : "no picture"), bad++;
        if (out) {
            VkBufferImageCopy r = {}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, r.imageExtent = {W, H, 1};
            vk.vkCmdCopyImageToBuffer(cb, out, VK_IMAGE_LAYOUT_GENERAL, back.b, 1, &r);
        }
        vk.vkEndCommandBuffer(cb);
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1, si.pCommandBuffers = &cb;
        if (!vk_check(vk.vkQueueSubmit(vkc.queue, 1, &si, VK_NULL_HANDLE), "submit") || !vk_check(vk.vkQueueWaitIdle(vkc.queue), "wait")) return 1;
        if (!out) continue;
        for (int i = 0; i < W * H; i++) memcpy(&gen[i * 3], (uint8_t *)back.p + i * 4, 3);
        truth(f - 0.5, mid);
        int sx = (int)(400 + FG * (f - 0.5));   // the square half way
        double all = psnr(mse(gen, mid, 0, 0, W, H)), rep = psnr(mse(prev, mid, 0, 0, W, H)), sq = psnr(mse(gen, mid, sx + 8, 148, sx + 72, 212)),
               hud = psnr(mse(gen, mid, 24, 20, 104, 44));
        printf("frame %d: generated %.1f dB from the true picture (showing the last frame again: %.1f dB); the moving square %.1f dB, the HUD %.1f dB\n", f, all, rep, sq, hud);
        if (all < rep + 6 || sq < 25 || hud < 30) printf("FAIL frame %d\n", f), bad++;
        shown++;
        if (argc > 1 && f == 4) ppm(argv[1], "prev", prev), ppm(argv[1], "cur", cur), ppm(argv[1], "true", mid), ppm(argv[1], "gen", gen);
    }
    vk_fg_release();
    if (shown != 8) printf("FAIL: %d pictures, 8 expected\n", shown), bad++;
    puts(bad ? "FAILED" : "ok");
    return bad != 0;
}
