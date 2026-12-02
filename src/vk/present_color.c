// [UIT 0488] Colour adjustment at the present (see present_color.h). One compute pass (shaders/color_grade.comp,
// compiled into color_grade_spv.h by tools/gen_fsr_spv.py) from the present thread's copy of the frame into an image
// of this file's own; with the game's own colours (the default) nothing is created or recorded.
#include "present_color.h"
#include "color_grade_spv.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "../runtime/logline.h"
#define LOG(...) uit_logline("[totk-color] " __VA_ARGS__)

// ---- the values: -1 / NaN until read from the settings, then the overlay's changes (read by the next present)
static _Atomic int g_preset = -1;
static _Atomic int g_val[UIT_COLOR_N];   // thousandths
static _Atomic int g_val_read;
static int milli(double v) { return (int)(v * 1000.0 + (v < 0 ? -0.5 : 0.5)); }
static void read_values(void) {
    if (atomic_load(&g_val_read)) return;
    for (int i = 0; i < UIT_COLOR_N; i++) atomic_store(&g_val[i], milli(uit_color_parse(i, getenv(kUitColorRange[i].key))));
    atomic_store(&g_val_read, 1);
}
int vkp_color_preset(void) {
    int p = atomic_load(&g_preset);
    if (p < 0) { p = uit_color_preset_parse(getenv("TOTK_COLOR_PRESET")); atomic_store(&g_preset, p); }
    return p;
}
void vkp_color_set_preset(int i) { if (i >= 0 && i < UIT_COLOR_PRESET_N) atomic_store(&g_preset, i); }
double vkp_color_value(int which) {
    if (which < 0 || which >= UIT_COLOR_N) return 0;
    read_values();
    int p = vkp_color_preset();
    if (p != UIT_COLOR_CUSTOM) return kUitColorPreset[p][which];   // what the profile stands for
    return (double)atomic_load(&g_val[which]) / 1000.0;
}
void vkp_color_set_value(int which, double v) {
    if (which < 0 || which >= UIT_COLOR_N) return;
    read_values();
    atomic_store(&g_val[which], milli(uit_color_clamp(which, v)));
}

int vkp_color_consts_now(float adj[4], float adj2[4]) {
    if (!vkp_color_preset()) return 0;
    double v[UIT_COLOR_N];
    for (int i = 0; i < UIT_COLOR_N; i++) v[i] = vkp_color_value(i);
    return uit_color_consts(v, adj, adj2);
}

// ---- Vulkan objects (present thread only)
typedef struct { int32_t offset[2], size[2]; float adj[4], adj2[4]; } push_t;
static int g_state;   // 0 not tried, 1 ready, -1 failed (no adjustment for the run, said once)
static VkDescriptorSetLayout g_dsl;
static VkPipelineLayout g_layout;
static VkPipeline g_pipe;
static VkSampler g_sampler;
static VkDescriptorPool g_pool;
static VkImage g_img;
static VkDeviceMemory g_mem;
static VkImageView g_view, g_src_view;
static uint32_t g_w, g_h;

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < vkc.memory.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (vkc.memory.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
static VkImageView make_view(VkImage img, VkFormat f) {
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = f, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView v = VK_NULL_HANDLE;
    if (!vk_check(vk.vkCreateImageView(vkc.device, &vi, NULL, &v), "colour image view")) v = VK_NULL_HANDLE;
    return v;
}
static int init(void) {
    VkDescriptorSetLayoutBinding b[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b};
    if (!vk_check(vk.vkCreateDescriptorSetLayout(vkc.device, &di, NULL, &g_dsl), "colour set layout")) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push_t)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (!vk_check(vk.vkCreatePipelineLayout(vkc.device, &li, NULL, &g_layout), "colour pipeline layout")) return 0;
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof color_grade_spv, .pCode = color_grade_spv};
    VkShaderModule m;
    if (!vk_check(vk.vkCreateShaderModule(vkc.device, &mi, NULL, &m), "colour shader")) return 0;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
        .layout = g_layout};
    int ok = vk_check(vk.vkCreateComputePipelines(vkc.device, VK_NULL_HANDLE, 1, &ci, NULL, &g_pipe), "colour pipeline");
    vk.vkDestroyShaderModule(vkc.device, m, NULL);
    if (!ok) return 0;
    VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    if (!vk_check(vk.vkCreateSampler(vkc.device, &si, NULL, &g_sampler), "colour sampler")) return 0;
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps};
    if (!vk_check(vk.vkCreateDescriptorPool(vkc.device, &pi, NULL, &g_pool), "colour descriptor pool")) return 0;
    LOG("colour adjustment ready (on a copy of the frame at the present)");
    return 1;
}
static void free_image(void) {
    if (g_view) vk.vkDestroyImageView(vkc.device, g_view, NULL);
    if (g_img) vk.vkDestroyImage(vkc.device, g_img, NULL);
    if (g_mem) vk.vkFreeMemory(vkc.device, g_mem, NULL);
    g_view = VK_NULL_HANDLE, g_img = VK_NULL_HANDLE, g_mem = VK_NULL_HANDLE, g_w = g_h = 0;
}
static int size_image(uint32_t w, uint32_t h) {
    if (g_img && g_w == w && g_h == h) return 1;
    free_image();   // the last call's work is done (the caller waited for its fence)
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (!vk_check(vk.vkCreateImage(vkc.device, &ci, NULL, &g_img), "colour image")) { g_img = VK_NULL_HANDLE; return 0; }
    VkMemoryRequirements req;
    vk.vkGetImageMemoryRequirements(vkc.device, g_img, &req);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                               .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (ai.memoryTypeIndex == UINT32_MAX || !vk_check(vk.vkAllocateMemory(vkc.device, &ai, NULL, &g_mem), "colour memory")) {
        g_mem = VK_NULL_HANDLE; free_image(); return 0;
    }
    vk.vkBindImageMemory(vkc.device, g_img, g_mem, 0);
    if (!(g_view = make_view(g_img, VK_FORMAT_R8G8B8A8_UNORM))) { free_image(); return 0; }
    g_w = w, g_h = h;
    return 1;
}
static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                    VkPipelineStageFlags s0, VkPipelineStageFlags s1) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src, .dstAccessMask = dst,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vk.vkCmdPipelineBarrier(cb, s0, s1, 0, 0, NULL, 0, NULL, 1, &b);
}

VkImage vkp_color_record(VkCommandBuffer cb, VkImage src, const int crop[4]) {
    int p = vkp_color_preset();
    if (!p || g_state < 0 || crop[2] <= 0 || crop[3] <= 0) return VK_NULL_HANDLE;
    double v[UIT_COLOR_N];
    for (int i = 0; i < UIT_COLOR_N; i++) v[i] = vkp_color_value(i);
    push_t pc = {{crop[0], crop[1]}, {crop[2], crop[3]}, {0}, {0}};
    if (!uit_color_consts(v, pc.adj, pc.adj2)) return VK_NULL_HANDLE;   // Custom at the neutral values: nothing to do
    if (!g_state) {
        g_state = init() ? 1 : -1;
        if (g_state < 0) { LOG("colour adjustment unavailable: the game's own colours"); return VK_NULL_HANDLE; }
    }
    static int said = -1;
    if (said != p) { said = p; LOG("colour profile %d (brightness %+.0f%%, contrast %.0f%%, saturation %.0f%%, gamma %.2f, warmth %+.0f)", p, v[0], v[1], v[2], v[3], v[4]); }
    if (g_src_view) { vk.vkDestroyImageView(vkc.device, g_src_view, NULL); g_src_view = VK_NULL_HANDLE; }
    vk.vkResetDescriptorPool(vkc.device, g_pool, 0);
    if (!size_image((uint32_t)crop[2], (uint32_t)crop[3])) return VK_NULL_HANDLE;
    if (!(g_src_view = make_view(src, VK_FORMAT_B8G8R8A8_UNORM))) return VK_NULL_HANDLE;
    VkDescriptorSet set;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g_pool, .descriptorSetCount = 1,
                                      .pSetLayouts = &g_dsl};
    if (!vk_check(vk.vkAllocateDescriptorSets(vkc.device, &ai, &set), "colour descriptor set")) return VK_NULL_HANDLE;
    VkDescriptorImageInfo ii = {g_sampler, g_src_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo oi = {VK_NULL_HANDLE, g_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi}};
    vk.vkUpdateDescriptorSets(vkc.device, 2, w, 0, NULL);
    const VkPipelineStageFlags CS = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, TR = VK_PIPELINE_STAGE_TRANSFER_BIT;
    barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, TR, CS);
    barrier(cb, g_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT, TR | CS, CS);
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipe);
    vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_layout, 0, 1, &set, 0, NULL);
    vk.vkCmdPushConstants(cb, g_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vk.vkCmdDispatch(cb, ((uint32_t)crop[2] + 7) / 8, ((uint32_t)crop[3] + 7) / 8, 1);
    barrier(cb, g_img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT, CS, TR | CS);
    barrier(cb, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, 0, CS, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    return g_img;
}
