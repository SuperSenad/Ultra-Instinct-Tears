/* [UIT 0492] Offscreen frames for HDR10 output, run on any Vulkan device (a software one such as Mesa's lavapipe is
 * enough): the real shaders (src/vk/shaders/hdr_*.comp / .frag, fsr1_*.comp with FSR_16F) on test pictures, read back
 * and compared with src/vk/hdr_math.h. Built and run by tools/tests/test_hdr_offscreen.py, which compiles the shaders.
 *   offscreen <dir with the .spv files>
 * Frames:
 *   1 encode: linear test colours (the HUD's white, mid-grey, the peak, far above the peak, the primaries, black)
 *     -> PQ signal values, against uit_hdr_encode_px and the published 10-bit codes;
 *   2 SDR source (a menu or movie frame, 8-bit sRGB bytes) through the same encode: its white lands on the HUD's white;
 *   3 the colour profile in linear light, against uit_hdr_grade;
 *   4 overlay blend (shaders/hdr_ui.frag over a PQ picture): opaque, half-covered and empty overlay pixels;
 *   5 the replacement tonemap (shaders/hdr_tonemap.frag) on a ramp of scene values: matches the game's curve in the
 *     shadows, keeps highlights above the SDR white, stays under the peak, monotonic, finite;
 *   6 FSR 1 EASU at 16 bits on a PQ ramp: more distinct levels than 8 bits could hold. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "hdr_math.h"

static VkInstance inst; static VkPhysicalDevice gpu; static VkDevice dev; static VkQueue q; static uint32_t fam;
static VkCommandPool pool; static VkPhysicalDeviceMemoryProperties mp;
static const char *dir;
static int fails;
#define CHECK(x, ...) do { if (!(x)) { fails++; printf("FAIL %d: %s: ", __LINE__, #x); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define VK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("%s: %d\n", #x, r_); exit(2); } } while (0)

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags f) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits >> i & 1) && (mp.memoryTypes[i].propertyFlags & f) == f) return i;
    exit(3);
}
static VkShaderModule module(const char *name) {
    char p[1024]; snprintf(p, sizeof p, "%s/%s.spv", dir, name);
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint32_t *w = malloc((size_t)n); if (fread(w, 1, (size_t)n, f) != (size_t)n) exit(2); fclose(f);
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)n, .pCode = w};
    VkShaderModule m; VK(vkCreateShaderModule(dev, &ci, NULL, &m)); free(w); return m;
}
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkFormat fmt; uint32_t w, h; } Img;
static Img image(uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags u) {
    Img m = {.fmt = fmt, .w = w, .h = h};
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = {w, h, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = 1, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = u | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VK(vkCreateImage(dev, &ci, NULL, &m.img));
    VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, m.img, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = memtype(r.memoryTypeBits, 0)};
    VK(vkAllocateMemory(dev, &ai, NULL, &m.mem)); VK(vkBindImageMemory(dev, m.img, m.mem, 0));
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = m.img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VK(vkCreateImageView(dev, &vi, NULL, &m.view));
    return m;
}
typedef struct { VkBuffer b; VkDeviceMemory m; void *p; } Buf;
static Buf buffer(VkDeviceSize n, VkBufferUsageFlags u) {
    Buf b;
    VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VK(vkCreateBuffer(dev, &ci, NULL, &b.b));
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, b.b, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size,
        .memoryTypeIndex = memtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VK(vkAllocateMemory(dev, &ai, NULL, &b.m)); VK(vkBindBufferMemory(dev, b.b, b.m, 0)); VK(vkMapMemory(dev, b.m, 0, VK_WHOLE_SIZE, 0, &b.p));
    return b;
}
static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = 0, .commandBufferCount = 1};
    VkCommandBuffer cb; VK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; VK(vkBeginCommandBuffer(cb, &bi)); return cb;
}
static void submit(VkCommandBuffer cb) {
    VK(vkEndCommandBuffer(cb));
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
    VK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE)); VK(vkQueueWaitIdle(q));
    vkFreeCommandBuffers(dev, pool, 1, &cb);
}
static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static size_t px_bytes(VkFormat f) { return f == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : f == VK_FORMAT_R32G32B32A32_SFLOAT ? 16 : 4; }
static void upload(Img *m, const void *data) {   // -> SHADER_READ_ONLY
    size_t n = (size_t)m->w * m->h * px_bytes(m->fmt);
    Buf b = buffer(n, 0); memcpy(b.p, data, n);
    VkCommandBuffer cb = begin();
    barrier(cb, m->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {m->w, m->h, 1}};
    vkCmdCopyBufferToImage(cb, b.b, m->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    barrier(cb, m->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    submit(cb);
    vkDestroyBuffer(dev, b.b, NULL); vkFreeMemory(dev, b.m, NULL);
}
static void download(Img *m, VkImageLayout from, void *out) {
    size_t n = (size_t)m->w * m->h * px_bytes(m->fmt);
    Buf b = buffer(n, 0);
    VkCommandBuffer cb = begin();
    barrier(cb, m->img, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {m->w, m->h, 1}};
    vkCmdCopyImageToBuffer(cb, m->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b.b, 1, &c);
    submit(cb);
    memcpy(out, b.p, n);
    vkDestroyBuffer(dev, b.b, NULL); vkFreeMemory(dev, b.m, NULL);
}
static float h2f(uint16_t h) {
    uint32_t s = h >> 15, e = h >> 10 & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? INFINITY : ldexpf((float)(m | 1024), (int)e - 25);
    return s ? -v : v;
}
static uint16_t f2h(float f) {   // round to nearest, normal range only (test values)
    if (f == 0) return 0;
    int e; float m = frexpf(fabsf(f), &e);   // f = m * 2^e, m in [0.5, 1)
    int he = e + 14;
    if (he <= 0) return (uint16_t)((f < 0) << 15 | (uint16_t)lroundf(fabsf(f) * 16777216.0f));
    uint32_t mant = (uint32_t)lroundf((m * 2 - 1) * 1024);
    if (mant == 1024) mant = 0, he++;
    if (he >= 31) return (uint16_t)((f < 0) << 15 | 0x7c00);
    return (uint16_t)((f < 0) << 15 | he << 10 | mant);
}
static VkSampler sampler(void) {
    VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSampler s; VK(vkCreateSampler(dev, &si, NULL, &s)); return s;
}

// a compute pass: sampler2D at 0, storage image at 1, push constants pc
static void compute(const char *shader, Img *src, Img *dst, const void *pc, uint32_t pcn) {
    VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
                                         {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b};
    VkDescriptorSetLayout dsl; VK(vkCreateDescriptorSetLayout(dev, &di, NULL, &dsl));
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, pcn};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkPipelineLayout pl; VK(vkCreatePipelineLayout(dev, &li, NULL, &pl));
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module(shader), .pName = "main"},
        .layout = pl};
    VkPipeline p; VK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p));
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps};
    VkDescriptorPool dp; VK(vkCreateDescriptorPool(dev, &pi, NULL, &dp));
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl};
    VkDescriptorSet set; VK(vkAllocateDescriptorSets(dev, &ai, &set));
    VkDescriptorImageInfo ii = {sampler(), src->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, oi = {VK_NULL_HANDLE, dst->view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
                                  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
                                 {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
                                  .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi}};
    vkUpdateDescriptorSets(dev, 2, w, 0, NULL);
    VkCommandBuffer cb = begin();
    barrier(cb, dst->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
    vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, pcn, pc);
    vkCmdDispatch(cb, (dst->w + 7) / 8, (dst->h + 7) / 8, 1);
    submit(cb);
}

// a full-screen draw of vert + frag into dst (loaded), with descriptors (set 0) and blending as given
typedef struct { uint32_t binding; VkDescriptorType type; Img *img; Buf *buf; VkDeviceSize range; } Res;
static void draw(const char *vert, const char *frag, Img *dst, VkImageLayout from, const Res *res, int nres, const void *pc, uint32_t pcn, int blend) {
    VkDescriptorSetLayoutBinding b[8]; VkDescriptorPoolSize ps[8];
    for (int i = 0; i < nres; i++) {
        b[i] = (VkDescriptorSetLayoutBinding){res[i].binding, res[i].type, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        ps[i] = (VkDescriptorPoolSize){res[i].type, 1};
    }
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = (uint32_t)nres, .pBindings = b};
    VkDescriptorSetLayout dsl; VK(vkCreateDescriptorSetLayout(dev, &di, NULL, &dsl));
    VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, pcn ? pcn : 16};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkPipelineLayout pl; VK(vkCreatePipelineLayout(dev, &li, NULL, &pl));
    VkPipelineShaderStageCreateInfo st[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = module(vert), .pName = "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = module(frag), .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport v = {0, 0, (float)dst->w, (float)dst->h, 0, 1}; VkRect2D s = {{0, 0}, {dst->w, dst->h}};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &v, .scissorCount = 1, .pScissors = &s};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1};
    VkPipelineColorBlendAttachmentState ba = {blend ? VK_TRUE : VK_FALSE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
        VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD, 0xf};
    VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &dst->fmt};
    VkGraphicsPipelineCreateInfo gi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri, .stageCount = 2, .pStages = st,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pColorBlendState = &cbs, .layout = pl};
    VkPipeline p; VK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gi, NULL, &p));
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = (uint32_t)nres, .pPoolSizes = ps};
    VkDescriptorPool dp; VK(vkCreateDescriptorPool(dev, &pi, NULL, &dp));
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl};
    VkDescriptorSet set; VK(vkAllocateDescriptorSets(dev, &ai, &set));
    VkSampler smp = sampler();
    for (int i = 0; i < nres; i++) {
        VkDescriptorImageInfo ii = {smp, res[i].img ? res[i].img->view : VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorBufferInfo bi = {res[i].buf ? res[i].buf->b : VK_NULL_HANDLE, 0, res[i].range};
        VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = res[i].binding, .descriptorCount = 1,
                                  .descriptorType = res[i].type, .pImageInfo = res[i].img ? &ii : NULL, .pBufferInfo = res[i].buf ? &bi : NULL};
        vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
    }
    VkCommandBuffer cb = begin();
    barrier(cb, dst->img, from, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dst->view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo rinfo = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = s, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &rinfo);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, NULL);
    if (pcn) vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, pcn, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    barrier(cb, dst->img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    submit(cb);
}

static void init(void) {
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VK(vkCreateInstance(&ici, NULL, &inst));
    uint32_t n = 1; vkEnumeratePhysicalDevices(inst, &n, &gpu);
    if (!n) { printf("no Vulkan device\n"); exit(77); }
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(gpu, &pp);
    printf("device: %s\n", pp.deviceName);
    vkGetPhysicalDeviceMemoryProperties(gpu, &mp);
    uint32_t nq = 8; VkQueueFamilyProperties qp[8]; vkGetPhysicalDeviceQueueFamilyProperties(gpu, &nq, qp);
    for (fam = 0; fam < nq && !(qp[fam].queueFlags & VK_QUEUE_GRAPHICS_BIT); fam++) {}
    float pri = 1;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = fam, .queueCount = 1, .pQueuePriorities = &pri};
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = VK_TRUE};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f13, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi};
    VK(vkCreateDevice(gpu, &dci, NULL, &dev));
    vkGetDeviceQueue(dev, fam, 0, &q);
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = fam};
    VK(vkCreateCommandPool(dev, &pci, NULL, &pool));
}

typedef struct { int32_t off[2], size[2]; float p[4], adj[4], adj2[4]; } EncPC;
static const double UI = 203, PEAK = 1000;

static void frame_encode(void) {
    enum { N = 9 };
    static const float in[N][3] = {{1, 1, 1}, {0.18f, 0.18f, 0.18f}, {1000.0f / 203, 1000.0f / 203, 1000.0f / 203}, {50, 50, 50},
                                   {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}, {2.0f, 0.5f, 0.1f}};
    uint16_t src[N * 4];
    for (int i = 0; i < N; i++) { for (int k = 0; k < 3; k++) src[4 * i + k] = f2h(in[i][k]); src[4 * i + 3] = f2h(1); }
    Img s = image(N, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT), d = image(N, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT);
    upload(&s, src);
    EncPC pc = {{0, 0}, {N, 1}, {(float)UI, (float)PEAK, 0, 0}, {0, 1, 1, 1}, {0}};
    compute("hdr_encode", &s, &d, &pc, sizeof pc);
    uint16_t out[N * 4]; download(&d, VK_IMAGE_LAYOUT_GENERAL, out);
    static const int want10[4] = {594, -1, 769, 769};
    double worst = 0;
    for (int i = 0; i < N; i++) {
        double x[3], e[3];
        for (int k = 0; k < 3; k++) x[k] = h2f(src[4 * i + k]);   // what the GPU read (the half-float input)
        uit_hdr_encode_px(x, 0, UI, PEAK, NULL, NULL, e);
        for (int k = 0; k < 3; k++) {
            double g = h2f(out[4 * i + k]), dd = fabs(g - e[k]);
            if (dd > worst) worst = dd;
            CHECK(dd < 2e-3, "encode pixel %d ch %d: gpu %.5f cpu %.5f", i, k, g, e[k]);
            if (i < 4 && want10[i] >= 0) CHECK(abs((int)lround(g * 1023) - want10[i]) <= 1, "pixel %d code %ld want %d", i, lround(g * 1023), want10[i]);
        }
    }
    double grey = uit_pq_decode(h2f(out[4 * 1 + 1]));
    CHECK(fabs(grey - 0.18 * UI) < 0.5, "mid-grey %.2f nits", grey);
    CHECK(lround(h2f(out[4 * 7]) * 1023) == 0, "black");
    printf("frame 1 encode: %d test colours, worst difference from hdr_math.h %.5f (PQ signal); white %ld, peak %ld, above the peak %ld (10-bit)\n",
           N, worst, lround(h2f(out[0]) * 1023), lround(h2f(out[8]) * 1023), lround(h2f(out[12]) * 1023));
}

static void frame_sdr(void) {   // an 8-bit sRGB menu frame through the same pass
    enum { N = 6 };
    static const uint8_t in[N][3] = {{255, 255, 255}, {128, 128, 128}, {0, 0, 0}, {255, 0, 0}, {0, 255, 0}, {40, 80, 200}};
    uint8_t src[N * 4];
    for (int i = 0; i < N; i++) { for (int k = 0; k < 3; k++) src[4 * i + k] = in[i][k]; src[4 * i + 3] = 255; }
    Img s = image(N, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT), d = image(N, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT);
    upload(&s, src);
    EncPC pc = {{0, 0}, {N, 1}, {(float)UI, (float)PEAK, 1, 0}, {0, 1, 1, 1}, {0}};
    compute("hdr_encode", &s, &d, &pc, sizeof pc);
    uint16_t out[N * 4]; download(&d, VK_IMAGE_LAYOUT_GENERAL, out);
    for (int i = 0; i < N; i++) {
        double x[3] = {in[i][0] / 255.0, in[i][1] / 255.0, in[i][2] / 255.0}, e[3];
        uit_hdr_encode_px(x, 1, UI, PEAK, NULL, NULL, e);
        for (int k = 0; k < 3; k++) CHECK(fabs(h2f(out[4 * i + k]) - e[k]) < 2e-3, "sdr pixel %d ch %d: gpu %.5f cpu %.5f", i, k, h2f(out[4 * i + k]), e[k]);
        // and back the way the F12 screenshot goes: the same bytes
        uint32_t v = 0;
        for (int k = 0; k < 3; k++) v |= (uint32_t)lround(h2f(out[4 * i + k]) * 1023) << (10 * k);
        uint8_t b[3]; uit_hdr_px_to_srgb8(v, 0, UI, b);
        for (int k = 0; k < 3; k++) CHECK(abs(b[k] - in[i][k]) <= 3, "screenshot round trip pixel %d ch %d: %d -> %d", i, k, in[i][k], b[k]);
    }
    printf("frame 2 SDR source (menu / movie bytes): white at %.0f nits as the HUD's, %d colours match; screenshot round trip within 3/255\n",
           uit_pq_decode(h2f(out[0])), N);
}

static void frame_grade(void) {
    enum { N = 5 };
    static const float in[N][3] = {{0.18f, 0.18f, 0.18f}, {1, 1, 1}, {0.6f, 0.3f, 0.1f}, {3, 2, 1}, {0.02f, 0.05f, 0.1f}};
    uint16_t src[N * 4];
    for (int i = 0; i < N; i++) { for (int k = 0; k < 3; k++) src[4 * i + k] = f2h(in[i][k]); src[4 * i + 3] = f2h(1); }
    Img s = image(N, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT), d = image(N, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT);
    upload(&s, src);
    static const float profiles[3][5] = {{0.0f, 1.15f, 1.35f, 0.95f, 0}, {0.02f, 1.1f, 1.15f, 1, 0}, {0, 1.02f, 1.05f, 1, 0.25f}};   // vivid, clarity, warm
    for (int pr = 0; pr < 3; pr++) {
        EncPC pc = {{0, 0}, {N, 1}, {(float)UI, (float)PEAK, 0, 1}, {profiles[pr][0], profiles[pr][1], profiles[pr][2], profiles[pr][3]}, {profiles[pr][4], 0, 0, 0}};
        compute("hdr_encode", &s, &d, &pc, sizeof pc);
        uint16_t out[N * 4]; download(&d, VK_IMAGE_LAYOUT_GENERAL, out);
        for (int i = 0; i < N; i++) {
            double x[3], e[3];
            for (int k = 0; k < 3; k++) x[k] = h2f(src[4 * i + k]);
            uit_hdr_encode_px(x, 0, UI, PEAK, pc.adj, pc.adj2, e);
            for (int k = 0; k < 3; k++) CHECK(fabs(h2f(out[4 * i + k]) - e[k]) < 2e-3, "profile %d pixel %d ch %d: gpu %.5f cpu %.5f", pr, i, k, h2f(out[4 * i + k]), e[k]);
        }
    }
    printf("frame 3 colour profiles in linear light: vivid, clarity, warm on %d colours match hdr_math.h\n", N);
}

static void frame_blend(void) {
    enum { N = 5 };
    // the picture: PQ of mid-grey; the overlay: premultiplied sRGB over clear 0 (as overlay_vk.c draws it)
    double pic = uit_pq_encode(0.18 * 203 * 1.0);
    uint16_t dst0[N * 4];
    for (int i = 0; i < N; i++) { for (int k = 0; k < 3; k++) dst0[4 * i + k] = f2h((float)pic); dst0[4 * i + 3] = f2h(1); }
    static const uint8_t ov[N][4] = {{255, 255, 255, 255}, {128, 128, 128, 255}, {64, 64, 64, 128}, {0, 0, 0, 0}, {200, 0, 0, 200}};
    Img d = image(N, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), u = image(N, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT);
    upload(&d, dst0); upload(&u, ov);
    float pc[4] = {(float)UI, 0, 0, 0};
    Res r = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &u, NULL, 0};
    draw("hdr_fullscreen_vert", "hdr_ui_frag", &d, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, &r, 1, pc, sizeof pc, 1);
    uint16_t out[N * 4]; download(&d, VK_IMAGE_LAYOUT_GENERAL, out);
    for (int i = 0; i < N; i++) {
        double a = ov[i][3] / 255.0, want[3];
        if (a <= 0) { for (int k = 0; k < 3; k++) want[k] = pic; }
        else {
            double c[3] = {uit_srgb_decode(fmin(ov[i][0] / 255.0 / a, 1)), uit_srgb_decode(fmin(ov[i][1] / 255.0 / a, 1)), uit_srgb_decode(fmin(ov[i][2] / 255.0 / a, 1))};
            uit_mat3(kUit709to2020, c, c);
            for (int k = 0; k < 3; k++) want[k] = uit_pq_encode(fmax(c[k], 0) * UI) * a + pic * (1 - a);
        }
        for (int k = 0; k < 3; k++) CHECK(fabs(h2f(out[4 * i + k]) - want[k]) < 4e-3, "blend pixel %d ch %d: gpu %.5f want %.5f", i, k, h2f(out[4 * i + k]), want[k]);
    }
    CHECK(fabs(uit_pq_decode(h2f(out[0])) - UI) < 2, "an opaque white overlay pixel at the HUD's white: %.1f nits", uit_pq_decode(h2f(out[0])));
    CHECK(fabs(h2f(out[12]) - pic) < 1e-3, "an empty overlay pixel leaves the picture");
    printf("frame 4 overlay blend: opaque white at %.0f nits, half cover and empty pixels as expected\n", uit_pq_decode(h2f(out[0])));
}

static void frame_tonemap(void) {
    enum { N = 64 };
    // the scene ramp (fp_t_tcb_A), no bloom (fp_t_tcb_8 = 0); c1[0].z: the grade's weight, c3[0] = (1, 0): grade 1
    float scene[N * 4], bloom[N * 4] = {0};
    double xs[N];
    for (int i = 0; i < N; i++) { xs[i] = 0.01 * pow(1.2, i); for (int k = 0; k < 3; k++) scene[4 * i + k] = (float)xs[i]; scene[4 * i + 3] = 1; }
    Img sa = image(N, 1, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT), sb = image(N, 1, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT);
    upload(&sa, scene); upload(&sb, bloom);
    Buf sup = buffer(65536, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT), c1 = buffer(65536, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT), c3 = buffer(65536, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    memset(sup.p, 0, 65536); memset(c1.p, 0, 65536); memset(c3.p, 0, 65536);
    double v[UIT_HDR_N] = {1000, 203, 203, 70};
    float hdr[4]; uit_hdr_support(v, hdr);
    memcpy((char *)sup.p + UIT_HDR_SUPPORT_OFF, hdr, 16);
    float w[4] = {0, 0, 0.1666667f, 0}, g[4] = {1, 0, 0, 0};
    memcpy(c1.p, w, 16); memcpy(c3.p, g, 16);
    Img d = image(N, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    uint16_t z[N * 4] = {0}; upload(&d, z);
    Res r[5] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &sup, UIT_HDR_SUPPORT_END}, {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &sb, NULL, 0},
                {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &sa, NULL, 0}, {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &c1, 65536},
                {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &c3, 65536}};
    draw("tonemap_vert", "hdr_tonemap", &d, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, r, 5, NULL, 0, 0);
    uint16_t out[N * 4]; download(&d, VK_IMAGE_LAYOUT_GENERAL, out);
    double prev = -1, top = 0, at1 = 0;
    int mono = 1, finite = 1;
    for (int i = 0; i < N; i++) {
        double y = h2f(out[4 * i + 1]);
        if (!isfinite(y)) finite = 0;
        if (y + 1e-3 < prev) mono = 0;
        prev = y; if (y > top) top = y;
        // the shadows: the game's 1 - e^-x with RenoDX's sRGB -> gamma 2.2 appearance correction (pow(srgb(y), 2.2))
        double game = 1 - exp(-xs[i]), want = pow(uit_srgb_encode(game), 2.2);
        if (xs[i] < 0.1) CHECK(fabs(y - want) < 0.01 * want + 2e-4, "shadows follow the game's curve: x %.4f y %.5f want %.5f", xs[i], y, want);
        if (xs[i] >= 1.0 && !at1) at1 = y;
    }
    CHECK(finite, "finite"); CHECK(mono, "monotonic");
    CHECK(top > 1.5, "highlights above the SDR white: top %.3f", top);
    CHECK(top <= 1000.0 / 203 * 1.15, "under the peak (with the 2.2 correction's margin): top %.3f of %.3f", top, 1000.0 / 203);
    printf("frame 5 tonemap: grey ramp 0.01..%.0f -> 0..%.3f x paper white (peak %.3f), shadows match the game's 1-e^-x (with the 2.2 correction), monotonic\n",
           xs[N - 1], top, 1000.0 / 203);
}

static void frame_fsr16(void) {
    enum { W = 1024, H = 1, OW = 2048 };
    uint16_t src[W * 4];
    for (int i = 0; i < W; i++) { float e = (float)uit_pq_encode(100 + 150.0 * i / W); for (int k = 0; k < 3; k++) src[4 * i + k] = f2h(e); src[4 * i + 3] = f2h(1); }
    Img s = image(W, H, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT), d = image(OW, H, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT);
    upload(&s, src);
    struct { float con[4]; int32_t crop[4]; int32_t size[2]; int32_t pad[2]; } pc = {{(float)W / OW, 1, 0, 0}, {0, 0, W, H}, {OW, H}, {0, 0}};
    pc.con[2] = 0.5f * pc.con[0] - 0.5f; pc.con[3] = 0.5f * pc.con[1] - 0.5f;
    compute("fsr1_easu16", &s, &d, &pc, sizeof pc);
    static uint16_t out[OW * 4]; download(&d, VK_IMAGE_LAYOUT_GENERAL, out);
    int levels = 0; uint16_t last = 0xffff; double lo = 2, hi = -1;
    for (int i = 0; i < OW; i++) { if (out[4 * i] != last) levels++, last = out[4 * i]; double e = h2f(out[4 * i]); if (e < lo) lo = e; if (e > hi) hi = e; }
    int span8 = (int)lround((hi - lo) * 255) + 1;
    CHECK(levels > 4 * span8, "16-bit EASU keeps the fine steps: %d levels where 8 bits hold %d", levels, span8);
    printf("frame 6 FSR 1 at 16 bits: a 100..250-nit PQ ramp keeps %d distinct levels (8 bits would hold %d)\n", levels, span8);
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    dir = argv[1];
    init();
    frame_encode();
    frame_sdr();
    frame_grade();
    frame_blend();
    frame_tonemap();
    frame_fsr16();
    printf(fails ? "%d failed\n" : "ok: HDR10 offscreen frames\n", fails);
    return fails != 0;
}
