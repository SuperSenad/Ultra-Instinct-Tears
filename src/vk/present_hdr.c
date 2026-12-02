// [UIT 0492] HDR10 output at the present (see present_hdr.h).
// Adapted in part from totk-pc-recomp (runtime/vk_hdr.c, MIT; Copyright (c) 2026 Valiantsin Dzerakh): the encode and
// the overlay blend; the decision (on only with an HDR10 display, for the whole run), the colour profile, the 16-bit
// FSR 1 path and the screenshots are this port's.
#include "present_hdr.h"
#include "present_color.h"
#include "overlay_vk.h"
#include "hdr_spv.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "../runtime/logline.h"
#define LOG(...) uit_logline("[totk-hdr] " __VA_ARGS__)

// ---- the decision
int uit_hdr_wanted(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("TOTK_HDR"); v = e && e[0] == '1' && !e[1]; }
    return v;
}
static int is_hdr10(const VkSurfaceFormatKHR *f) {
    return f->colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT &&
           (f->format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f->format == VK_FORMAT_A2R10G10B10_UNORM_PACK32);
}
static int g_on;
static void decide(void) {
    g_on = 0;
    if (!uit_hdr_wanted()) return;
    if (!vkc.has_colorspace || !vkc.surface || !vkc.gpu) {
        LOG("TOTK_HDR=1: %s: SDR", !vkc.has_colorspace ? "the Vulkan loader has no HDR colour spaces" : "no window");
        return;
    }
    uint32_t n = 0;
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(vkc.gpu, vkc.surface, &n, NULL);
    VkSurfaceFormatKHR *fm = calloc(n ? n : 1, sizeof *fm);
    if (fm) vk.vkGetPhysicalDeviceSurfaceFormatsKHR(vkc.gpu, vkc.surface, &n, fm);
    VkSurfaceFormatKHR f;
    g_on = fm && vkp_hdr_pick_format(fm, n, &f);
    free(fm);
    if (g_on) LOG("HDR10 on: format %d, peak %.0f nits, paper white %.0f, HUD %.0f, hue correction %.0f%%%s", (int)f.format,
                  uit_hdr_value(UIT_HDR_PEAK), uit_hdr_value(UIT_HDR_GAME), uit_hdr_value(UIT_HDR_UI), uit_hdr_value(UIT_HDR_HUE),
                  vkc.has_hdr_metadata ? "" : " (no HDR metadata: the display uses its own peak)");
    else LOG("TOTK_HDR=1: the display reports no HDR10 format (turn on HDR in the system's display settings): SDR, "
             "the game's own tonemap");
}
int uit_hdr_on(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    if (!uit_hdr_wanted()) return 0;
    pthread_once(&once, decide);
    return g_on;
}

const uint32_t *uit_hdr_tonemap_spv(size_t *words) {
    *words = sizeof hdr_tonemap_spv / 4;
    return hdr_tonemap_spv;
}

// ---- the settings
static _Atomic int g_val[UIT_HDR_N];   // tenths
static _Atomic int g_read;
static pthread_mutex_t g_read_mu = PTHREAD_MUTEX_INITIALIZER;
static void read_values(void) {
    if (atomic_load(&g_read)) return;
    pthread_mutex_lock(&g_read_mu);
    if (!atomic_load(&g_read)) {
        for (int i = 0; i < UIT_HDR_N; i++) atomic_store(&g_val[i], (int)(uit_hdr_parse(i, getenv(kUitHdrRange[i].key)) * 10 + 0.5));
        atomic_store(&g_read, 1);
    }
    pthread_mutex_unlock(&g_read_mu);
}
double uit_hdr_value(int which) {
    if (which < 0 || which >= UIT_HDR_N) return 0;
    read_values();
    return atomic_load(&g_val[which]) / 10.0;
}
void uit_hdr_set_value(int which, double v) {
    if (which < 0 || which >= UIT_HDR_N) return;
    read_values();
    atomic_store(&g_val[which], (int)(uit_hdr_clamp(which, v) * 10 + 0.5));
}
void uit_hdr_support_values(float out[4]) {
    double v[UIT_HDR_N];
    for (int i = 0; i < UIT_HDR_N; i++) v[i] = uit_hdr_value(i);
    uit_hdr_support(v, out);
}

int vkp_hdr_pick_format(const VkSurfaceFormatKHR *fm, uint32_t n, VkSurfaceFormatKHR *out) {
    int best = -1;
    for (uint32_t i = 0; i < n; i++)   // A2B10G10R10 (R low, as the RGBA16F source) first
        if (is_hdr10(&fm[i]) && (best < 0 || fm[i].format == VK_FORMAT_A2B10G10R10_UNORM_PACK32)) best = (int)i;
    if (best < 0) return 0;
    *out = fm[best];
    return 1;
}

// ---- Vulkan objects (present thread only)
static _Atomic int g_enc_state;   // 0 not tried, 1 ready, -1 failed
static _Atomic int g_ui_state;    // 0 not tried, 1 ready, -1 failed (vkp_hdr_failed: SDR from then on)
int vkp_hdr_failed(void) { return atomic_load(&g_enc_state) < 0 || atomic_load(&g_ui_state) < 0; }
static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < vkc.memory.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (vkc.memory.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
static VkImageView make_view(VkImage img, VkFormat f) {
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = f, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView v = VK_NULL_HANDLE;
    if (!vk_check(vk.vkCreateImageView(vkc.device, &vi, NULL, &v), "HDR image view")) v = VK_NULL_HANDLE;
    return v;
}
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; uint32_t w, h; } img_t;
static void free_image(img_t *t) {
    if (t->view) vk.vkDestroyImageView(vkc.device, t->view, NULL);
    if (t->img) vk.vkDestroyImage(vkc.device, t->img, NULL);
    if (t->mem) vk.vkFreeMemory(vkc.device, t->mem, NULL);
    *t = (img_t){0};
}
static int make_image(img_t *t, uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags usage) {
    if (t->img && t->w == w && t->h == h) return 1;
    free_image(t);
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f,
        .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (!vk_check(vk.vkCreateImage(vkc.device, &ci, NULL, &t->img), "HDR image")) return 0;
    VkMemoryRequirements req;
    vk.vkGetImageMemoryRequirements(vkc.device, t->img, &req);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                               .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (ai.memoryTypeIndex == UINT32_MAX || !vk_check(vk.vkAllocateMemory(vkc.device, &ai, NULL, &t->mem), "HDR memory")) {
        free_image(t);
        return 0;
    }
    vk.vkBindImageMemory(vkc.device, t->img, t->mem, 0);
    if (!(t->view = make_view(t->img, f))) { free_image(t); return 0; }
    t->w = w, t->h = h;
    return 1;
}
static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                    VkPipelineStageFlags s0, VkPipelineStageFlags s1) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src, .dstAccessMask = dst,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vk.vkCmdPipelineBarrier(cb, s0, s1, 0, 0, NULL, 0, NULL, 1, &b);
}
static VkShaderModule module(const uint32_t *code, size_t bytes) {
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!vk_check(vk.vkCreateShaderModule(vkc.device, &mi, NULL, &m), "HDR shader module")) m = VK_NULL_HANDLE;
    return m;
}

static VkSwapchainKHR g_sc;   // the HDR10 swapchain (its metadata)
static void set_metadata(VkSwapchainKHR sc) {
    static PFN_vkSetHdrMetadataEXT p;
    if (!vkc.has_hdr_metadata) return;
    if (!p) p = (PFN_vkSetHdrMetadataEXT)vk.vkGetDeviceProcAddr(vkc.device, "vkSetHdrMetadataEXT");
    if (!p) return;
    float peak = (float)uit_hdr_value(UIT_HDR_PEAK), white = (float)uit_hdr_value(UIT_HDR_GAME);
    VkHdrMetadataEXT md = {VK_STRUCTURE_TYPE_HDR_METADATA_EXT,   // Rec. 2020 primaries, D65
        .displayPrimaryRed = {0.708f, 0.292f}, .displayPrimaryGreen = {0.170f, 0.797f}, .displayPrimaryBlue = {0.131f, 0.046f},
        .whitePoint = {0.3127f, 0.3290f}, .maxLuminance = peak, .minLuminance = 0.0f,
        .maxContentLightLevel = peak, .maxFrameAverageLightLevel = white};
    p(vkc.device, 1, &sc, &md);
}

// the encode pass
typedef struct { int32_t offset[2], size[2]; float p[4], adj[4], adj2[4]; } enc_push_t;   // hdr_encode.comp's

static VkDescriptorSetLayout g_enc_dsl;
static VkPipelineLayout g_enc_layout;
static VkPipeline g_enc_pipe;
static VkSampler g_sampler;
static VkDescriptorPool g_enc_pool;
static img_t g_enc;
static VkImageView g_src_view;

static int enc_init(void) {
    VkDescriptorSetLayoutBinding b[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b};
    if (!vk_check(vk.vkCreateDescriptorSetLayout(vkc.device, &di, NULL, &g_enc_dsl), "HDR set layout")) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(enc_push_t)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_enc_dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (!vk_check(vk.vkCreatePipelineLayout(vkc.device, &li, NULL, &g_enc_layout), "HDR pipeline layout")) return 0;
    VkShaderModule m = module(hdr_encode_spv, sizeof hdr_encode_spv);
    if (!m) return 0;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
        .layout = g_enc_layout};
    int ok = vk_check(vk.vkCreateComputePipelines(vkc.device, VK_NULL_HANDLE, 1, &ci, NULL, &g_enc_pipe), "HDR encode pipeline");
    vk.vkDestroyShaderModule(vkc.device, m, NULL);
    if (!ok) return 0;
    VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    if (!vk_check(vk.vkCreateSampler(vkc.device, &si, NULL, &g_sampler), "HDR sampler")) return 0;
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 + 2}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps};
    return vk_check(vk.vkCreateDescriptorPool(vkc.device, &pi, NULL, &g_enc_pool), "HDR descriptor pool");
}

VkImage vkp_hdr_encode(VkCommandBuffer cb, VkImage src, VkFormat src_fmt, const int crop[4]) {
    if (g_enc_state < 0 || crop[2] <= 0 || crop[3] <= 0) return VK_NULL_HANDLE;
    if (!g_enc_state) {
        g_enc_state = enc_init() ? 1 : -1;
        if (g_enc_state < 0) { LOG("the HDR10 encode pass is unavailable: back to SDR for this run"); return VK_NULL_HANDLE; }
    }
    if (g_src_view) { vk.vkDestroyImageView(vkc.device, g_src_view, NULL); g_src_view = VK_NULL_HANDLE; }
    vk.vkResetDescriptorPool(vkc.device, g_enc_pool, 0);
    if (!make_image(&g_enc, (uint32_t)crop[2], (uint32_t)crop[3], VK_FORMAT_R16G16B16A16_SFLOAT,
                    VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return VK_NULL_HANDLE;
    if (!(g_src_view = make_view(src, src_fmt))) return VK_NULL_HANDLE;
    VkDescriptorSet set;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g_enc_pool,
                                      .descriptorSetCount = 1, .pSetLayouts = &g_enc_dsl};
    if (!vk_check(vk.vkAllocateDescriptorSets(vkc.device, &ai, &set), "HDR descriptor set")) return VK_NULL_HANDLE;
    VkDescriptorImageInfo ii = {g_sampler, g_src_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo oi = {VK_NULL_HANDLE, g_enc.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi}};
    vk.vkUpdateDescriptorSets(vkc.device, 2, w, 0, NULL);
    static double sent_peak = -1, sent_white = -1;   // the overlay changed the peak or paper white: new metadata
    if (g_sc && (sent_peak != uit_hdr_value(UIT_HDR_PEAK) || sent_white != uit_hdr_value(UIT_HDR_GAME))) {
        sent_peak = uit_hdr_value(UIT_HDR_PEAK), sent_white = uit_hdr_value(UIT_HDR_GAME);
        set_metadata(g_sc);
    }
    int f16 = src_fmt == VK_FORMAT_R16G16B16A16_SFLOAT;
    enc_push_t pc = {{crop[0], crop[1]}, {crop[2], crop[3]},
                     {(float)uit_hdr_value(UIT_HDR_UI), (float)uit_hdr_value(UIT_HDR_PEAK), f16 ? 0.0f : 1.0f, 0}, {0}, {0}};
    // the colour profile (Graphics > Colour), in linear light here (present_color.c's pass is not used with HDR10)
    if (vkp_color_consts_now(pc.adj, pc.adj2)) pc.p[3] = 1;
    static int said = -1;
    int what = f16 * 2 + (pc.p[3] > 0);
    if (said != what) {
        said = what;
        LOG("present: %s%s", f16 ? "the game's float frame (HDR)" : "the 8-bit window texture as SDR at the HUD brightness (menu, movie, "
            "or no float frame found)", pc.p[3] > 0 ? ", colour profile in linear light" : "");
    }
    const VkPipelineStageFlags CS = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, TR = VK_PIPELINE_STAGE_TRANSFER_BIT;
    barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, TR, CS);
    barrier(cb, g_enc.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT, TR | CS, CS);
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_enc_pipe);
    vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_enc_layout, 0, 1, &set, 0, NULL);
    vk.vkCmdPushConstants(cb, g_enc_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vk.vkCmdDispatch(cb, ((uint32_t)crop[2] + 7) / 8, ((uint32_t)crop[3] + 7) / 8, 1);
    barrier(cb, g_enc.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT, CS, TR | CS);
    barrier(cb, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, 0, CS, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    return g_enc.img;
}

// ---- the overlay: drawn into an 8-bit image per frame in flight, blended over in PQ at the HUD brightness
#define UI_SLOTS 2
static img_t g_ui[UI_SLOTS];
static VkFormat g_ui_fmt;   // the blend pipeline's (the swapchain's) format
static VkPipeline g_ui_pipe;
static VkPipelineLayout g_ui_layout;
static VkDescriptorSetLayout g_ui_dsl;
static VkDescriptorPool g_ui_pool;
static VkDescriptorSet g_ui_set[UI_SLOTS];
static struct { VkImage img; VkImageView view; } g_sc_views[8];


static VkPipeline ui_pipeline(VkFormat format) {
    VkShaderModule mv = module(hdr_fullscreen_vert_spv, sizeof hdr_fullscreen_vert_spv), mf = module(hdr_ui_frag_spv, sizeof hdr_ui_frag_spv);
    VkPipeline p = VK_NULL_HANDLE;
    if (mv && mf) {
        VkPipelineShaderStageCreateInfo st[2] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = mv, .pName = "main"},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = mf, .pName = "main"}};
        VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                     .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
        VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
        VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                   .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        VkPipelineColorBlendAttachmentState ba = {VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
            VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD,
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};
        VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
        VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn};
        VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1,
                                            .pColorAttachmentFormats = &format};
        VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri, .stageCount = 2, .pStages = st,
            .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
            .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &ds, .layout = g_ui_layout};
        if (!vk_check(vk.vkCreateGraphicsPipelines(vkc.device, VK_NULL_HANDLE, 1, &ci, NULL, &p), "HDR overlay pipeline")) p = VK_NULL_HANDLE;
    }
    if (mv) vk.vkDestroyShaderModule(vkc.device, mv, NULL);
    if (mf) vk.vkDestroyShaderModule(vkc.device, mf, NULL);
    return p;
}
static int ui_init(void) {
    if (g_enc_state == 0) g_enc_state = enc_init() ? 1 : -1;   // the sampler
    if (g_enc_state < 0) return 0;
    VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b};
    if (!vk_check(vk.vkCreateDescriptorSetLayout(vkc.device, &di, NULL, &g_ui_dsl), "HDR overlay set layout")) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_ui_dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (!vk_check(vk.vkCreatePipelineLayout(vkc.device, &li, NULL, &g_ui_layout), "HDR overlay layout")) return 0;
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, UI_SLOTS};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = UI_SLOTS, .poolSizeCount = 1, .pPoolSizes = &ps};
    if (!vk_check(vk.vkCreateDescriptorPool(vkc.device, &pi, NULL, &g_ui_pool), "HDR overlay pool")) return 0;
    VkDescriptorSetLayout l[UI_SLOTS] = {g_ui_dsl, g_ui_dsl};
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g_ui_pool,
                                      .descriptorSetCount = UI_SLOTS, .pSetLayouts = l};
    return vk_check(vk.vkAllocateDescriptorSets(vkc.device, &ai, g_ui_set), "HDR overlay sets");
}


void vkp_hdr_swapchain(VkSwapchainKHR sc, VkExtent2D size) {
    for (int i = 0; i < 8; i++) {   // the swapchain's views (the caller waited for the present work)
        if (g_sc_views[i].view) vk.vkDestroyImageView(vkc.device, g_sc_views[i].view, NULL);
        g_sc_views[i].view = VK_NULL_HANDLE, g_sc_views[i].img = VK_NULL_HANDLE;
    }
    for (int i = 0; i < UI_SLOTS; i++) free_image(&g_ui[i]);   // overlay_vk.c forgot its views of them (ovk_swapchain_gone)
    g_sc = sc;
    if (!sc) return;
    set_metadata(sc);   // (and again when the peak or paper white change: vkp_hdr_encode)
    LOG("HDR10 swapchain %ux%u", size.width, size.height);
}

int vkp_hdr_overlay(VkCommandBuffer cb, VkImage img, uint32_t idx, VkFormat format, VkExtent2D size, unsigned slot,
                    const VkFence *fences, unsigned nfences) {
    if (slot >= UI_SLOTS || idx >= 8 || g_ui_state < 0) return 0;
    if (!g_ui_state) {
        g_ui_state = ui_init() ? 1 : -1;
        if (g_ui_state < 0) { LOG("the overlay's HDR blend is unavailable: back to SDR for this run"); return 0; }
    }
    if (!g_ui_pipe || g_ui_fmt != format) {
        if (g_ui_pipe) { vk.vkWaitForFences(vkc.device, nfences, fences, VK_TRUE, UINT64_MAX); vk.vkDestroyPipeline(vkc.device, g_ui_pipe, NULL); }
        g_ui_fmt = format;
        if (!(g_ui_pipe = ui_pipeline(format))) { g_ui_state = -1; LOG("no HDR overlay pipeline: back to SDR for this run"); return 0; }
    }
    img_t *u = &g_ui[slot];
    int fresh = !u->img;
    if (!make_image(u, size.width, size.height, VK_FORMAT_R8G8B8A8_UNORM,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return 0;
    if (fresh) {
        VkDescriptorImageInfo ii = {g_sampler, u->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_ui_set[slot], .dstBinding = 0, .descriptorCount = 1,
                                  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
        vk.vkUpdateDescriptorSets(vkc.device, 1, &w, 0, NULL);
    }
    if (g_sc_views[idx].img != img) {
        if (g_sc_views[idx].view) vk.vkDestroyImageView(vkc.device, g_sc_views[idx].view, NULL);
        g_sc_views[idx].view = make_view(img, format);
        g_sc_views[idx].img = g_sc_views[idx].view ? img : VK_NULL_HANDLE;
    }
    if (!g_sc_views[idx].view) return 0;
    // the overlay, as on an SDR swapchain, into the cleared 8-bit image (its views there: overlay_vk.c's slots 8 + slot)
    const VkPipelineStageFlags TR = VK_PIPELINE_STAGE_TRANSFER_BIT, FS = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                               CA = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier(cb, u->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, FS | TR, TR);
    VkClearColorValue zero = {{0, 0, 0, 0}};
    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk.vkCmdClearColorImage(cb, u->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
    if (!ovk_record_to(cb, u->img, 8 + slot, VK_FORMAT_R8G8B8A8_UNORM, size, slot, fences, nfences, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
        return 0;
    barrier(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, TR, CA);
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = g_sc_views[idx].view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, size}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vk.vkCmdBeginRendering(cb, &ri);
    VkViewport vp = {0, 0, (float)size.width, (float)size.height, 0, 1};
    VkRect2D sc = {{0, 0}, size};
    vk.vkCmdSetViewport(cb, 0, 1, &vp);
    vk.vkCmdSetScissor(cb, 0, 1, &sc);
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_ui_pipe);
    vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_ui_layout, 0, 1, &g_ui_set[slot], 0, NULL);
    float p[4] = {(float)uit_hdr_value(UIT_HDR_UI), 0, 0, 0};
    vk.vkCmdPushConstants(cb, g_ui_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, p);
    vk.vkCmdDraw(cb, 3, 1, 0, 0);
    vk.vkCmdEndRendering(cb);
    barrier(cb, img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0,
            CA, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    return 1;
}
