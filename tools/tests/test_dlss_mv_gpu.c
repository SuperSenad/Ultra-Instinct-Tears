// [UIT 0464, 0465] The motion-vector shaders run on a Vulkan device (any: a software one such as SwiftShader does):
// dlss_mv.comp with and without a game motion buffer merged (the encodings vkb_mvfit.h measures: UV with a bias and
// the other sign; channels z/w with the axes swapped; a clear value; the sky), and dlss_mvstat.comp's samples.
// cc -O2 -Isrc/vk -Isrc/gfx -I<Vulkan-Headers>/include tools/tests/test_dlss_mv_gpu.c -ldl -lm -o /tmp/t/mvgpu && VK_ICD_FILENAMES=/opt/google/chrome/vk_swiftshader_icd.json /tmp/t/mvgpu
// No Vulkan device: "SKIP" and exit 0.
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "dlss_mv_spv.h"
#include "vkb_mvfit.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define VKF(n) static PFN_##n n
VKF(vkGetInstanceProcAddr); VKF(vkCreateInstance); VKF(vkEnumeratePhysicalDevices);
VKF(vkGetPhysicalDeviceMemoryProperties); VKF(vkCreateDevice); VKF(vkGetDeviceQueue); VKF(vkCreateImage); VKF(vkGetImageMemoryRequirements);
VKF(vkAllocateMemory); VKF(vkBindImageMemory); VKF(vkCreateImageView); VKF(vkCreateBuffer); VKF(vkGetBufferMemoryRequirements);
VKF(vkBindBufferMemory); VKF(vkMapMemory); VKF(vkCreateShaderModule); VKF(vkCreateDescriptorSetLayout); VKF(vkCreatePipelineLayout);
VKF(vkCreateComputePipelines); VKF(vkCreateSampler); VKF(vkCreateDescriptorPool); VKF(vkAllocateDescriptorSets); VKF(vkUpdateDescriptorSets);
VKF(vkCreateCommandPool); VKF(vkAllocateCommandBuffers); VKF(vkBeginCommandBuffer); VKF(vkEndCommandBuffer); VKF(vkCmdPipelineBarrier);
VKF(vkCmdCopyBufferToImage); VKF(vkCmdCopyImageToBuffer); VKF(vkCmdBindPipeline); VKF(vkCmdBindDescriptorSets); VKF(vkCmdPushConstants);
VKF(vkCmdDispatch); VKF(vkQueueSubmit); VKF(vkQueueWaitIdle); VKF(vkResetCommandBuffer);

static VkDevice dev; static VkQueue q; static VkPhysicalDeviceMemoryProperties memp; static VkCommandBuffer cb;
enum { W = 160, H = 96 };

static uint32_t mtype(uint32_t bits, VkMemoryPropertyFlags f) {
    for (uint32_t i = 0; i < memp.memoryTypeCount; i++) if ((bits >> i & 1) && (memp.memoryTypes[i].propertyFlags & f) == f) return i;
    return 0;
}
typedef struct { VkImage img; VkImageView view; VkFormat f; } img_t;
static img_t mkimg(VkFormat f, uint32_t w, uint32_t h) {
    img_t t = {0}; t.f = f;
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {w, h, 1}, .mipLevels = 1,
        .arrayLayers = 1, .samples = 1, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    vkCreateImage(dev, &ci, NULL, &t.img);
    VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, t.img, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = mtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    VkDeviceMemory m; vkAllocateMemory(dev, &ai, NULL, &m); vkBindImageMemory(dev, t.img, m, 0);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t.img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCreateImageView(dev, &vi, NULL, &t.view);
    return t;
}
typedef struct { VkBuffer b; void *p; } buf_t;
static buf_t mkbuf(VkDeviceSize n, VkBufferUsageFlags u) {
    buf_t b; VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u};
    vkCreateBuffer(dev, &ci, NULL, &b.b);
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, b.b, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size,
                               .memoryTypeIndex = mtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory m; vkAllocateMemory(dev, &ai, NULL, &m); vkBindBufferMemory(dev, b.b, m, 0);
    vkMapMemory(dev, m, 0, n, 0, &b.p);
    return b;
}
static void begin(void) { vkResetCommandBuffer(cb, 0); VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkBeginCommandBuffer(cb, &bi); }
static void submit(void) { vkEndCommandBuffer(cb); VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb}; vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE); vkQueueWaitIdle(q); }
static void barrier(VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static void upload(img_t *t, const float *data, int comps, uint32_t w, uint32_t h) {   // 32-bit float formats only
    buf_t s = mkbuf((VkDeviceSize)w * h * comps * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    memcpy(s.p, data, (size_t)w * h * comps * 4);
    begin();
    barrier(t->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {w, h, 1}};
    vkCmdCopyBufferToImage(cb, s.b, t->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    submit();
}
static float half2f(uint16_t h) {
    int e = h >> 10 & 31, m = h & 1023; float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexpf((float)(m | 1024), e - 25);
    return h & 0x8000 ? -v : v;
}
static void readback_rg16(img_t *t, float *out) {
    buf_t s = mkbuf((VkDeviceSize)W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    begin();
    VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
    vkCmdCopyImageToBuffer(cb, t->img, VK_IMAGE_LAYOUT_GENERAL, s.b, 1, &r);
    submit();
    const uint16_t *h = (const uint16_t *)s.p;
    for (int i = 0; i < W * H * 2; i++) out[i] = half2f(h[i]);
}
static VkPipeline pipe_of(const uint32_t *code, size_t size, VkPipelineLayout pl) {
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
    VkShaderModule m; if (vkCreateShaderModule(dev, &mi, NULL, &m)) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"}, .layout = pl};
    VkPipeline p = VK_NULL_HANDLE; vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    return p;
}

// the same push constants as src/gfx/vkb_dlss.c (mv_push)
typedef struct { float reproj[16]; int32_t size[2]; int32_t prev_valid, flags; float jitter[2], pad[2]; float gfit[4]; float gclear[4]; } mv_push;
_Static_assert(sizeof(mv_push) == 128, "mv_push: the shader puts gfit at 96");
typedef struct { int32_t size[2], grid[2]; int32_t pair; uint32_t seq; } st_push;

int main(void) {
    void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) { printf("SKIP: no Vulkan loader\n"); return 0; }
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
#define GI(n) n = (PFN_##n)vkGetInstanceProcAddr(inst, #n)
    VkInstance inst = VK_NULL_HANDLE;
    GI(vkCreateInstance);
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    if (vkCreateInstance(&ici, NULL, &inst)) { printf("SKIP: no Vulkan instance\n"); return 0; }
    GI(vkEnumeratePhysicalDevices); GI(vkGetPhysicalDeviceMemoryProperties); GI(vkCreateDevice);
    uint32_t n = 1; VkPhysicalDevice gpu;
    if (vkEnumeratePhysicalDevices(inst, &n, &gpu) < 0 || !n) { printf("SKIP: no Vulkan device\n"); return 0; }
    vkGetPhysicalDeviceMemoryProperties(gpu, &memp);
    float prio = 1; VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi};
    if (vkCreateDevice(gpu, &dci, NULL, &dev)) { printf("SKIP: no Vulkan device\n"); return 0; }
#define GD(n) n = (PFN_##n)vkGetInstanceProcAddr(inst, #n)
    GD(vkGetDeviceQueue); GD(vkCreateImage); GD(vkGetImageMemoryRequirements); GD(vkAllocateMemory); GD(vkBindImageMemory); GD(vkCreateImageView);
    GD(vkCreateBuffer); GD(vkGetBufferMemoryRequirements); GD(vkBindBufferMemory); GD(vkMapMemory); GD(vkCreateShaderModule);
    GD(vkCreateDescriptorSetLayout); GD(vkCreatePipelineLayout); GD(vkCreateComputePipelines); GD(vkCreateSampler); GD(vkCreateDescriptorPool);
    GD(vkAllocateDescriptorSets); GD(vkUpdateDescriptorSets); GD(vkCreateCommandPool); GD(vkAllocateCommandBuffers); GD(vkBeginCommandBuffer);
    GD(vkEndCommandBuffer); GD(vkCmdPipelineBarrier); GD(vkCmdCopyBufferToImage); GD(vkCmdCopyImageToBuffer); GD(vkCmdBindPipeline);
    GD(vkCmdBindDescriptorSets); GD(vkCmdPushConstants); GD(vkCmdDispatch); GD(vkQueueSubmit); GD(vkQueueWaitIdle); GD(vkResetCommandBuffer);
    vkGetDeviceQueue(dev, 0, 0, &q);
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool pool; vkCreateCommandPool(dev, &pci, NULL, &pool);
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    vkAllocateCommandBuffers(dev, &cai, &cb);

    // ---- dlss_mv.comp: the same layout as vkb_dlss.c init_objects (0 and 5 samplers, 1..4 and 6 storage images)
    VkDescriptorSetLayoutBinding b[9];   // [UIT 0473] 7, 8: the per-draw motion (flag 16, not set here)
    for (uint32_t i = 0; i < 9; i++) b[i] = (VkDescriptorSetLayoutBinding){i, i == 0 || i == 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 9, .pBindings = b};
    VkDescriptorSetLayout dsl; vkCreateDescriptorSetLayout(dev, &di, NULL, &dsl);
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(mv_push)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkPipelineLayout pl; vkCreatePipelineLayout(dev, &li, NULL, &pl);
    VkPipeline mvp = pipe_of(dlss_mv_spv, sizeof dlss_mv_spv, pl);
    if (!mvp) { printf("SKIP: the device refused dlss_mv.comp (SPIR-V version?)\n"); return 0; }
    VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSampler samp; vkCreateSampler(dev, &si, NULL, &samp);
    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 16}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4}};
    VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 8, .poolSizeCount = 3, .pPoolSizes = ps};
    VkDescriptorPool dp; vkCreateDescriptorPool(dev, &dpi, NULL, &dp);
    VkDescriptorSetAllocateInfo dai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl};
    VkDescriptorSet set; vkAllocateDescriptorSets(dev, &dai, &set);

    // the scene: depth 0.5 everywhere, sky (1.0) in the top 16 rows
    static float dep[W * H], zero[W * H * 4];
    for (int i = 0; i < W * H; i++) dep[i] = i / W < 16 ? 1.0f : 0.5f;
    img_t depth = mkimg(VK_FORMAT_R32_SFLOAT, W, H), prevd = mkimg(VK_FORMAT_R32_SFLOAT, W, H), mv = mkimg(VK_FORMAT_R16G16_SFLOAT, W, H),
          dout = mkimg(VK_FORMAT_R32_SFLOAT, W, H), mask = mkimg(VK_FORMAT_R16_SFLOAT, W, H),
          cam = mkimg(VK_FORMAT_R16G16_SFLOAT, W, H), game2 = mkimg(VK_FORMAT_R32G32_SFLOAT, W / 2, H / 2), game4 = mkimg(VK_FORMAT_R32G32B32A32_SFLOAT, W, H);
    upload(&depth, dep, 1, W, H); upload(&prevd, dep, 1, W, H);
    begin(); barrier(mv.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL); barrier(dout.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    barrier(mask.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    barrier(cam.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL); submit();
    // camera: the previous frame saw everything 0.1 NDC further right -> motion (prev - cur) = +0.05 * W px in x
    const float CAMX = 0.05f * W, CAMY = 0;
    // game buffers. game2 (half size, RG32F): UV, the other sign, a 0.5 bias: c = 0.5 - motion / W (x), 0.5 - motion / H (y);
    // an object (x 40..79, y 40..63 in scene pixels) moves by (10, -4); its own value elsewhere = the camera's
    static float g2[(W / 2) * (H / 2) * 2], g4[W * H * 4];
    for (int y = 0; y < H / 2; y++) for (int x = 0; x < W / 2; x++) {
        int obj = x >= 20 && x < 40 && y >= 20 && y < 32;
        float mx = obj ? 10 : CAMX, my = obj ? -4 : CAMY;
        g2[(y * (W / 2) + x) * 2] = 0.5f - mx / W; g2[(y * (W / 2) + x) * 2 + 1] = 0.5f - my / H;
    }
    // game4 (RGBA32F): xy junk, zw = NDC with the axes swapped (z = -2 * my / H, w = 2 * mx / W); the object; a clear value
    // (z = w = 7) in x >= 120 (moving things only there: those pixels keep the camera motion)
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        int obj = x >= 40 && x < 80 && y >= 40 && y < 64;
        float mx = obj ? 10 : CAMX, my = obj ? -4 : CAMY;
        float *t = &g4[(y * W + x) * 4];
        t[0] = 123; t[1] = -55;
        t[2] = -2 * my / H; t[3] = 2 * mx / W;
        if (x >= 120) t[2] = t[3] = 7;
    }
    upload(&game2, g2, 2, W / 2, H / 2); upload(&game4, g4, 4, W, H);
    (void)zero;

    static float out[W * H * 2];
    for (int test = 0; test < 3; test++) {
        img_t *gm = test == 0 ? &depth : test == 1 ? &game2 : &game4;
        VkDescriptorImageInfo ii[9] = {{samp, depth.view, VK_IMAGE_LAYOUT_GENERAL}, {0, prevd.view, VK_IMAGE_LAYOUT_GENERAL}, {0, mv.view, VK_IMAGE_LAYOUT_GENERAL},
                                       {0, dout.view, VK_IMAGE_LAYOUT_GENERAL}, {0, mask.view, VK_IMAGE_LAYOUT_GENERAL}, {samp, gm->view, VK_IMAGE_LAYOUT_GENERAL},
                                       {0, cam.view, VK_IMAGE_LAYOUT_GENERAL}, {0, cam.view, VK_IMAGE_LAYOUT_GENERAL}, {0, prevd.view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w[9];
        for (uint32_t i = 0; i < 9; i++) w[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = i, .descriptorCount = 1,
            .descriptorType = b[i].descriptorType, .pImageInfo = &ii[i]};
        vkUpdateDescriptorSets(dev, 9, w, 0, NULL);
        mv_push p; memset(&p, 0, sizeof p);
        for (int i = 0; i < 4; i++) p.reproj[i * 5] = 1;
        p.reproj[12] = 0.1f;   // column-major: x += 0.1 * w
        p.size[0] = W; p.size[1] = H; p.prev_valid = 1;
        if (test == 1) { p.flags = 2; p.gfit[0] = -1.0f / W; p.gfit[1] = 0.5f; p.gfit[2] = -1.0f / H; p.gfit[3] = 0.5f; p.gclear[3] = MVF_MERGE_PX; }
        if (test == 2) {   // cx = -2/H * my, cy = 2/W * mx: u = cx / a0 = my, v = cy / a1 = mx, swapped
            p.flags = 2 | 4 | 8; p.gfit[0] = -2.0f / H; p.gfit[2] = 2.0f / W; p.gclear[0] = 7; p.gclear[1] = 7; p.gclear[2] = 1; p.gclear[3] = MVF_MERGE_PX;
        }
        begin();
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, mvp);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
        vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
        vkCmdDispatch(cb, (W + 7) / 8, (H + 7) / 8, 1);
        submit();
        readback_rg16(&mv, out);
        int bad_cam = 0, bad_obj = 0, bad_sky = 0, bad_clear = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            float mx = out[(y * W + x) * 2], my = out[(y * W + x) * 2 + 1];
            int obj = x >= 40 && x < 80 && y >= 40 && y < 64, sky = y < 16;
            int cam_ok = fabsf(mx - CAMX) < 0.02f && fabsf(my - CAMY) < 0.02f, obj_ok = fabsf(mx - 10) < 0.05f && fabsf(my + 4) < 0.05f;
            if (sky) bad_sky += !cam_ok;                       // the sky: never the game's value
            else if (test == 2 && x >= 120) bad_clear += !cam_ok;
            else if (obj && test) bad_obj += !obj_ok;
            else bad_cam += !cam_ok;
        }
        printf("dlss_mv.comp %s: camera pixels wrong %d, object wrong %d, sky wrong %d, clear wrong %d\n",
               test == 0 ? "camera only" : test == 1 ? "+ game UV (half size)" : "+ game NDC zw swapped", bad_cam, bad_obj, bad_sky, bad_clear);
        CHECK(bad_cam == 0 && bad_obj == 0 && bad_sky == 0 && bad_clear == 0);
        if (test) {   // binding 6: the camera motion alone, everywhere (what the check samples while merging)
            static float co[W * H * 2]; readback_rg16(&cam, co); int bc = 0;
            for (int i = 0; i < W * H; i++) bc += !(fabsf(co[i * 2] - CAMX) < 0.02f && fabsf(co[i * 2 + 1] - CAMY) < 0.02f);
            printf("  camera-only copy wrong %d\n", bc); CHECK(bc == 0);
        }
    }

    // ---- dlss_mvstat.comp: the samples (candidate game4 channels zw; the motion from the last pass)
    VkDescriptorSetLayoutBinding sb[3] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
                                          {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
                                          {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo sdi = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = sb};
    VkDescriptorSetLayout sdsl; vkCreateDescriptorSetLayout(dev, &sdi, NULL, &sdsl);
    VkPushConstantRange spr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(st_push)};
    VkPipelineLayoutCreateInfo sli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sdsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &spr};
    VkPipelineLayout spl; vkCreatePipelineLayout(dev, &sli, NULL, &spl);
    VkPipeline stp = pipe_of(dlss_mvstat_spv, sizeof dlss_mvstat_spv, spl);
    CHECK(stp != VK_NULL_HANDLE);
    VkDescriptorSetAllocateInfo sai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &sdsl};
    VkDescriptorSet sset; vkAllocateDescriptorSets(dev, &sai, &sset);
    buf_t sbuf = mkbuf(16 + MVF_N * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(sbuf.p, 0, 16 + MVF_N * 16);
    VkDescriptorImageInfo s0 = {samp, game4.view, VK_IMAGE_LAYOUT_GENERAL}, s1 = {0, mv.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo s2 = {sbuf.b, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet sw[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sset, .dstBinding = 0, .descriptorCount = 1, .descriptorType = sb[0].descriptorType, .pImageInfo = &s0},
                                  {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sset, .dstBinding = 1, .descriptorCount = 1, .descriptorType = sb[1].descriptorType, .pImageInfo = &s1},
                                  {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sset, .dstBinding = 2, .descriptorCount = 1, .descriptorType = sb[2].descriptorType, .pBufferInfo = &s2}};
    vkUpdateDescriptorSets(dev, 3, sw, 0, NULL);
    st_push sp = {{W, H}, {MVF_GX, MVF_GY}, 1, 4242};
    begin();
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, stp);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, spl, 0, 1, &sset, 0, NULL);
    vkCmdPushConstants(cb, spl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof sp, &sp);
    vkCmdDispatch(cb, (MVF_GX + 7) / 8, (MVF_GY + 3) / 4, 1);
    submit();
    const uint32_t *seq = (const uint32_t *)sbuf.p; const mvf_s *smp = (const mvf_s *)((const char *)sbuf.p + 16);
    CHECK(*seq == 4242);
    int bad = 0;
    for (int i = 0; i < MVF_N; i++) {
        int gx = i % MVF_GX, gy = i / MVF_GX;
        int px = (int)((gx + 0.5f) / MVF_GX * W), py = (int)((gy + 0.5f) / MVF_GY * H);
        const float *t = &g4[(py * W + px) * 4];
        float mx = out[(py * W + px) * 2], my = out[(py * W + px) * 2 + 1];
        if (smp[i].cx != t[2] || smp[i].cy != t[3] || smp[i].mx != mx || smp[i].my != my) bad++;
    }
    printf("dlss_mvstat.comp: %d of %d samples wrong\n", bad, MVF_N);
    CHECK(bad == 0);

    // ---- end to end: frames with a depth field and a moving camera; the game target holds the motion as UV with the other
    // sign and a 0.5 bias; dlss_mv.comp -> dlss_mvstat.comp -> vkb_mvfit.h must confirm it and measure that encoding,
    // and must not confirm a target holding the depth instead
    {
        static float dz[W * H], gt[W * H * 2], gz[W * H * 2];
        for (int i = 0; i < W * H; i++) { dz[i] = 0.2f + 0.7f * (float)((i * 2654435761u >> 7) % 1000) / 1000.0f; gz[i * 2] = dz[i]; gz[i * 2 + 1] = 1 - dz[i]; }
        upload(&depth, dz, 1, W, H); upload(&prevd, dz, 1, W, H);
        img_t gimg = mkimg(VK_FORMAT_R32G32_SFLOAT, W, H), zimg = mkimg(VK_FORMAT_R32G32_SFLOAT, W, H);
        upload(&zimg, gz, 2, W, H);
        mvf_cand cg, cz; memset(&cg, 0, sizeof cg); memset(&cz, 0, sizeof cz);
        cg.key = 2; cz.key = 4; cg.fmt = cz.fmt = 0x16; cg.w = cz.w = W; cg.h = cz.h = H;
        for (int f = 0; f < 160 && cg.state == 0; f++) {
            int still = f % 5 == 4;
            float kx = still ? 0 : 0.04f * (1 + f % 3) * (f & 1 ? 1 : -1), ky = still ? 0 : 0.03f * (1 + f % 4), tx = still ? 0 : 0.01f * (f % 7);
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {   // x' = x + kx * zn + tx, y' = y + ky * zn (NDC, y up)
                float zn = dz[y * W + x] * 2 - 1, mx = (kx * zn + tx) * 0.5f * W, my = -(ky * zn) * 0.5f * H;
                gt[(y * W + x) * 2] = 0.5f - mx / W; gt[(y * W + x) * 2 + 1] = 0.5f - my / H;
            }
            upload(&gimg, gt, 2, W, H);
            mv_push p; memset(&p, 0, sizeof p);
            for (int i = 0; i < 4; i++) p.reproj[i * 5] = 1;
            p.reproj[8] = kx; p.reproj[9] = ky; p.reproj[12] = tx;   // column 2 (z) rows 0, 1; column 3 row 0
            p.size[0] = W; p.size[1] = H; p.prev_valid = 1;
            VkDescriptorImageInfo ii[9] = {{samp, depth.view, VK_IMAGE_LAYOUT_GENERAL}, {0, prevd.view, VK_IMAGE_LAYOUT_GENERAL}, {0, mv.view, VK_IMAGE_LAYOUT_GENERAL},
                                           {0, dout.view, VK_IMAGE_LAYOUT_GENERAL}, {0, mask.view, VK_IMAGE_LAYOUT_GENERAL}, {samp, depth.view, VK_IMAGE_LAYOUT_GENERAL},
                                           {0, cam.view, VK_IMAGE_LAYOUT_GENERAL}, {0, cam.view, VK_IMAGE_LAYOUT_GENERAL}, {0, prevd.view, VK_IMAGE_LAYOUT_GENERAL}};
            VkWriteDescriptorSet w[9];
            for (uint32_t i = 0; i < 9; i++) w[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = i, .descriptorCount = 1,
                .descriptorType = b[i].descriptorType, .pImageInfo = &ii[i]};
            vkUpdateDescriptorSets(dev, 9, w, 0, NULL);
            begin();
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, mvp);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
            vkCmdDispatch(cb, (W + 7) / 8, (H + 7) / 8, 1);
            submit();
            for (int which = 0; which < 2; which++) {
                VkDescriptorImageInfo c0 = {samp, which ? zimg.view : gimg.view, VK_IMAGE_LAYOUT_GENERAL};
                VkWriteDescriptorSet cw = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sset, .dstBinding = 0, .descriptorCount = 1, .descriptorType = sb[0].descriptorType, .pImageInfo = &c0};
                vkUpdateDescriptorSets(dev, 1, &cw, 0, NULL);
                st_push q2 = {{W, H}, {MVF_GX, MVF_GY}, 0, 100u + (unsigned)f};
                begin();
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, stp);
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, spl, 0, 1, &sset, 0, NULL);
                vkCmdPushConstants(cb, spl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof q2, &q2);
                vkCmdDispatch(cb, (MVF_GX + 7) / 8, (MVF_GY + 3) / 4, 1);
                submit();
                mvf_fit fit; mvf_fit_frame(smp, MVF_N, &fit);
                mvf_cand *c = which ? &cz : &cg;
                mvf_add(c, &fit); mvf_judge(c);
            }
        }
        char line[640]; mvf_use u;
        mvf_describe(&cg, W, H, line, sizeof line); printf("end to end, motion target: %s\n", line);
        CHECK(cg.state == 1 && mvf_use_of(&cg, &u) && !u.swap && fabsf(u.a0 * W + 1) < 0.03f && fabsf(u.b0 - 0.5f) < 0.01f && fabsf(u.a1 * H + 1) < 0.03f);
        mvf_describe(&cz, W, H, line, sizeof line); printf("end to end, depth target: %s\n", line);
        CHECK(cz.state != 1);
    }
    if (fails) { printf("test_dlss_mv_gpu: %d FAILED\n", fails); return 1; }
    printf("test_dlss_mv_gpu: all passed\n");
    return 0;
}
