// [UIT 0574] AMD FSR 3 frame generation (see vk_fg.h).
//
// Ported from totk-pc-recomp (https://github.com/valentderah/totk-pc-recomp @ 9cca9c9, MIT, Copyright (c) 2026 Valiantsin
// Dzerakh) runtime/vk_fg.cpp, which in turn ports Savage Wind (https://github.com/Revivedx/SavageWindRecomp @ bf6146c, MIT)
// runtime/nvn/vulkan/framegen.cpp: the shader lookup, the contexts (what the SDK's ffx-api provider makes: a shared backend
// context for what the two effects exchange, the optical flow context and the interpolation context on a second backend),
// the parameters of the three calls, and the HUD-less copy made by a draw so its bytes equal the game's own.
//
// Left out here: HDR10 (frame generation is off with it), the timing statistics and the test pictures. Different here: this
// renderer's upscaler makes the depth and the motion vectors, and the images are allocated and waited for its way.
#include "vk_fg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <malloc.h>
#endif

#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <FidelityFX/host/ffx_frameinterpolation.h>
#include <FidelityFX/host/ffx_opticalflow.h>
#include <ffx_shader_blobs.h>

extern "C" {
#include "../runtime/logline.h"
int uit_hdr_on(void);   // present_hdr.c
uint64_t runtime_now_ns(void);
uint64_t vkb_fence_submitted(void);
uint64_t vkb_fence_completed(void);
void vkb_fence_wait(uint64_t value, uint64_t timeout_ns);
}
#include "fg_hudless_spv.h"
#include "ffx_shaders_vk.h"   // AMD's shaders as SPIR-V: 32-bit floats, motion vectors at the scene's size without jitter
#define FLOG(...) uit_logline("[totk-fg] " __VA_ARGS__)

enum { FI_PERM_DEPTH_INVERTED = 1 << 2 };   // ffx_frameinterpolation_private.h
extern "C" int vk_fg_blob(uint32_t effect, uint32_t pass, uint32_t options, void *out) {
    if (effect == FFX_EFFECT_FRAMEINTERPOLATION && pass < FFX_FRAMEINTERPOLATION_PASS_COUNT) {
        memcpy(out, &ffx_fi_blobs[options & FI_PERM_DEPTH_INVERTED ? 1 : 0][pass], sizeof(FfxShaderBlob));
        return 1;
    }
    if (effect == FFX_EFFECT_OPTICALFLOW && pass < FFX_OPTICALFLOW_PASS_COUNT) {
        memcpy(out, &ffx_of_blobs[pass], sizeof(FfxShaderBlob));
        return 1;
    }
    return 0;
}

enum { R_OF_VECTOR, R_OF_SCD, R_DEPTH, R_MV = R_DEPTH + 2, R_PREV = R_MV + 2, R_COUNT = R_PREV + 2 };
struct Img { VkImage img; VkDeviceMemory mem; VkImageView view; };
struct Config { uint32_t dw, dh, rw, rh; VkFormat fmt; };

static struct {
    bool live, failed;
    Config cfg;
    FfxInterface shared, fi_if;
    void *scratch_shared, *scratch_fi;
    uint32_t shared_id;
    FfxOpticalflowContext of;
    FfxFrameInterpolationContext fi;
    FfxResourceInternal res[R_COUNT];
    uint64_t ring[FFX_MAX_QUEUED_FRAMES], ring_n, waits;   // the submission each generate went into (wait_ring)
    unsigned toggle;
    uint64_t frame_id, last_ns;
    bool prepared, hl_ok, gen_ok, chain, reset;            // this frame; chain: the last frame was generated from
    float near_z, far_z, fov_y, dt_ms;
    uint32_t rw, rh;
    VkFormat win_fmt;
    int k;                                                 // the pair of images this frame writes
    uint32_t iw, ih;
    Img hl_srgb, hl[2], out[2];
    uint64_t gens, resets, skipped, logged;
} g;

static struct {   // the HUD-less copy's draw
    bool tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
} hd;

#define TRY(x)                                                                                                    \
    do {                                                                                                          \
        FfxErrorCode e_ = (x);                                                                                    \
        if (e_ != FFX_OK) { FLOG("%s failed (%#x): frame generation off for this run", #x, (unsigned)e_); return false; } \
    } while (0)

extern "C" int vk_fg_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("TOTK_FRAME_GEN");
        on = e && e[0] == '1';
        if (on && uit_hdr_on()) on = 0, FLOG("[UIT 0574] frame generation does not work with HDR10 yet: off");
        else if (on) FLOG("[UIT 0574] frame generation on (TOTK_FRAME_GEN=1): it starts with the first frame FSR 3.1 or DLSS upscales");
    }
    return on && !g.failed;
}

// The backend calls these unchecked: the debug labels (only there with validation), and a core function by its old name
static VKAPI_ATTR void VKAPI_CALL no_label(VkCommandBuffer, const VkDebugUtilsLabelEXT *) {}
static VKAPI_ATTR void VKAPI_CALL no_label_end(VkCommandBuffer) {}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL device_proc(VkDevice d, const char *name) {
    PFN_vkVoidFunction f = vk.vkGetDeviceProcAddr(d, name);
    if (f) return f;
    if (!strcmp(name, "vkGetBufferMemoryRequirements2KHR")) return vk.vkGetDeviceProcAddr(d, "vkGetBufferMemoryRequirements2");
    if (!strcmp(name, "vkCmdBeginDebugUtilsLabelEXT")) return (PFN_vkVoidFunction)no_label;
    if (!strcmp(name, "vkCmdEndDebugUtilsLabelEXT")) return (PFN_vkVoidFunction)no_label_end;
    return nullptr;
}
static void *scratch_alloc(size_t n) {   // the backend's context, aligned past malloc's 16 bytes
#ifdef _WIN32
    void *p = _aligned_malloc(n, 256);
#else
    void *p = aligned_alloc(256, n);
#endif
    if (p) memset(p, 0, n);
    return p;
}
static void scratch_free(void *p) {
#ifdef _WIN32
    _aligned_free(p);
#else
    free(p);
#endif
}
static bool make_backend(FfxInterface *i, void **scratch, size_t contexts) {
    size_t n = (ffxGetScratchMemorySizeVK(vkc.gpu, contexts) + 255) & ~(size_t)255;
    if (!(*scratch = scratch_alloc(n))) { FLOG("no memory for the backend: frame generation off for this run"); return false; }
    VkDeviceContext dc = {vkc.device, vkc.gpu, device_proc};
    TRY(ffxGetInterfaceVK(i, ffxGetDeviceVK(&dc), *scratch, n, contexts));
    return true;
}
static void sdk_destroy(void) {   // the device is idle or the contexts never recorded anything
    if (g.live) {
        for (int i = 0; i < R_COUNT; i++) g.shared.fpDestroyResource(&g.shared, g.res[i], g.shared_id);
        ffxFrameInterpolationContextDestroy(&g.fi);
        ffxOpticalflowContextDestroy(&g.of);
        g.shared.fpDestroyBackendContext(&g.shared, g.shared_id);
    }
    scratch_free(g.scratch_shared), scratch_free(g.scratch_fi);
    g.scratch_shared = g.scratch_fi = nullptr;
    memset(&g.of, 0, sizeof g.of), memset(&g.fi, 0, sizeof g.fi), memset(g.res, 0, sizeof g.res), memset(g.ring, 0, sizeof g.ring);
    g.ring_n = 0, g.live = false;
}
static bool create(const Config *c) {
    g.cfg = *c;
    if (!make_backend(&g.shared, &g.scratch_shared, 1) || !make_backend(&g.fi_if, &g.scratch_fi, 2)) return false;
    TRY(g.shared.fpCreateBackendContext(&g.shared, FFX_EFFECT_SHAREDAPIBACKEND, nullptr, &g.shared_id));
    FfxOpticalflowContextDescription od = {};
    od.backendInterface = g.fi_if;
    od.resolution = {c->dw, c->dh};
    TRY(ffxOpticalflowContextCreate(&g.of, &od));
    FfxFrameInterpolationContextDescription fd = {};
    fd.backendInterface = g.fi_if;
    fd.maxRenderSize = {c->rw, c->rh};
    fd.displaySize = {c->dw, c->dh};
    fd.backBufferFormat = ffxGetSurfaceFormatVK(c->fmt);
    fd.previousInterpolationSourceFormat = ffxGetSurfaceFormatVK(VK_FORMAT_R8G8B8A8_UNORM);   // the HUD-less picture's
    TRY(ffxFrameInterpolationContextCreate(&g.fi, &fd));
    FfxOpticalflowSharedResourceDescriptions ord = {};
    TRY(ffxOpticalflowGetSharedResourceDescriptions(&g.of, &ord));
    TRY(g.shared.fpCreateResource(&g.shared, &ord.opticalFlowVector, g.shared_id, &g.res[R_OF_VECTOR]));
    TRY(g.shared.fpCreateResource(&g.shared, &ord.opticalFlowSCD, g.shared_id, &g.res[R_OF_SCD]));
    FfxFrameInterpolationSharedResourceDescriptions frd = {};
    TRY(ffxFrameInterpolationGetSharedResourceDescriptions(&g.fi, &frd));
    for (int i = 0; i < 2; i++) {
        TRY(g.shared.fpCreateResource(&g.shared, &frd.dilatedDepth, g.shared_id, &g.res[R_DEPTH + i]));
        TRY(g.shared.fpCreateResource(&g.shared, &frd.dilatedMotionVectors, g.shared_id, &g.res[R_MV + i]));
        TRY(g.shared.fpCreateResource(&g.shared, &frd.reconstructedPrevNearestDepth, g.shared_id, &g.res[R_PREV + i]));
    }
    g.live = true;
    return true;
}

// ---- images
static void full_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, NULL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo di = {};
    di.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, di.memoryBarrierCount = 1, di.pMemoryBarriers = &mb;
    vk.vkCmdPipelineBarrier2(cb, &di);
}
static void img_free(Img *m) {
    if (m->view) vk.vkDestroyImageView(vkc.device, m->view, NULL);
    if (m->img) vk.vkDestroyImage(vkc.device, m->img, NULL);
    if (m->mem) vk.vkFreeMemory(vkc.device, m->mem, NULL);
    *m = Img{};
}
static bool img_make(VkCommandBuffer cb, Img *m, uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags u, bool view) {
    VkImageCreateInfo ii = {};
    ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, ii.imageType = VK_IMAGE_TYPE_2D, ii.format = f, ii.extent = {w, h, 1};
    ii.mipLevels = 1, ii.arrayLayers = 1, ii.samples = VK_SAMPLE_COUNT_1_BIT, ii.tiling = VK_IMAGE_TILING_OPTIMAL, ii.usage = u;
    if (vk.vkCreateImage(vkc.device, &ii, NULL, &m->img) != VK_SUCCESS) return m->img = VK_NULL_HANDLE, false;
    VkMemoryRequirements mr;
    vk.vkGetImageMemoryRequirements(vkc.device, m->img, &mr);
    VkMemoryAllocateInfo ai = {};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, ai.allocationSize = mr.size, ai.memoryTypeIndex = UINT32_MAX;
    for (uint32_t i = 0; i < vkc.memory.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; i++)
        if (mr.memoryTypeBits >> i & 1 && vkc.memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ai.memoryTypeIndex = i;
    if (ai.memoryTypeIndex == UINT32_MAX || vk.vkAllocateMemory(vkc.device, &ai, NULL, &m->mem) != VK_SUCCESS) return m->mem = VK_NULL_HANDLE, false;
    if (vk.vkBindImageMemory(vkc.device, m->img, m->mem, 0) != VK_SUCCESS) return false;
    if (view) {
        VkImageViewCreateInfo vi = {};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, vi.image = m->img, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = f;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vk.vkCreateImageView(vkc.device, &vi, NULL, &m->view) != VK_SUCCESS) return m->view = VK_NULL_HANDLE, false;
    }
    VkImageMemoryBarrier2 b = {};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, b.image = m->img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo di = {};
    di.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &b;
    vk.vkCmdPipelineBarrier2(cb, &di);
    return true;
}
// Everything handed to the GPU so far is done. Never called with work of this file in the command buffer being recorded that
// uses what goes: the images and contexts are remade before the frame's first use of them.
static void idle(void) {
    vk_queue_lock();
    vk.vkDeviceWaitIdle(vkc.device);
    vk_queue_unlock();
}
static void images_free(void) {
    img_free(&g.hl_srgb);
    for (int i = 0; i < 2; i++) img_free(&g.hl[i]), img_free(&g.out[i]);
    g.iw = g.ih = 0;
}
static bool images_for(VkCommandBuffer cb, uint32_t w, uint32_t h) {
    if (g.iw == w && g.ih == h) return true;
    if (g.iw) idle();
    images_free();
    const VkImageUsageFlags t = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    bool ok = img_make(cb, &g.hl_srgb, w, h, VK_FORMAT_R8G8B8A8_SRGB, t | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, true);
    for (int i = 0; i < 2 && ok; i++)
        ok = img_make(cb, &g.hl[i], w, h, VK_FORMAT_R8G8B8A8_UNORM, t | VK_IMAGE_USAGE_SAMPLED_BIT, false) &&
             img_make(cb, &g.out[i], w, h, VK_FORMAT_R8G8B8A8_UNORM, t | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, false);
    if (!ok) {   // (what was made stays until vk_fg_release: this command buffer already has their first barriers)
        FLOG("no memory for the %ux%u pictures: frame generation off for this run", w, h);
        g.failed = true;
        return false;
    }
    g.iw = w, g.ih = h;
    return true;
}
static FfxResource res(VkImage img, VkFormat f, uint32_t w, uint32_t h, bool write, const wchar_t *name) {   // in GENERAL, left so
    VkImageCreateInfo ci = {};
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, ci.imageType = VK_IMAGE_TYPE_2D, ci.format = f, ci.extent = {w, h, 1};
    ci.mipLevels = 1, ci.arrayLayers = 1, ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (write ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    return ffxGetResourceVK((void *)img, ffxGetImageResourceDescriptionVK(img, ci, write ? FFX_RESOURCE_USAGE_UAV : FFX_RESOURCE_USAGE_READ_ONLY),
                            name, write ? FFX_RESOURCE_STATE_UNORDERED_ACCESS : FFX_RESOURCE_STATE_GENERIC_READ);
}
static FfxResource shared(int i) { return g.shared.fpGetResource(&g.shared, g.res[i]); }

// ---- the frame
extern "C" int vk_fg_scene(VkCommandBuffer cb, const FgScene *s) {
    g.prepared = g.hl_ok = false;
    if (!vk_fg_on()) return 0;
    // made for the largest scene seen and the output's size at least, so the game's own changes of size do not remake them
    if (!g.win_fmt) g.win_fmt = VK_FORMAT_B8G8R8A8_UNORM;
    Config want = {s->ow, s->oh, s->w > s->ow ? s->w : s->ow, s->h > s->oh ? s->h : s->oh, g.win_fmt};
    if (g.live && g.cfg.rw > want.rw) want.rw = g.cfg.rw;
    if (g.live && g.cfg.rh > want.rh) want.rh = g.cfg.rh;
    if (!g.live || memcmp(&g.cfg, &want, sizeof want)) {
        if (g.live) idle();
        sdk_destroy();
        if (!create(&want)) {
            sdk_destroy();
            g.failed = true;
            return 0;
        }
        g.chain = false;
        FLOG("FSR 3 frame generation ready: %ux%u pictures from scenes up to %ux%u", want.dw, want.dh, want.rw, want.rh);
    }
    uint64_t now = runtime_now_ns();
    double dt = g.last_ns ? (double)(now - g.last_ns) / 1e6 : 0;
    g.last_ns = now;
    g.dt_ms = dt > 0 && dt < 100 ? (float)dt : 16.67f;
    g.near_z = s->near_z, g.far_z = s->far_z, g.fov_y = s->fov_y;
    bool resized = s->w != g.rw || s->h != g.rh;   // last frame's depth and motion are of another size: start over
    g.rw = s->w, g.rh = s->h;
    g.toggle ^= 1;
    FfxFrameInterpolationPrepareDescription pd = {};
    pd.commandList = ffxGetCommandListVK(cb);
    pd.renderSize = {s->w, s->h};
    pd.motionVectorScale = {1.0f, 1.0f};
    pd.jitterOffset = {s->jx, s->jy};
    pd.frameTimeDelta = g.dt_ms;
    pd.cameraNear = s->near_z, pd.cameraFar = s->far_z, pd.cameraFovAngleVertical = s->fov_y;
    pd.viewSpaceToMetersFactor = 1;
    pd.depth = res(s->depth, VK_FORMAT_D32_SFLOAT, s->w, s->h, false, L"FG_Depth");
    pd.motionVectors = res(s->mv, VK_FORMAT_R16G16_SFLOAT, s->w, s->h, false, L"FG_MotionVectors");
    pd.frameID = ++g.frame_id;
    pd.dilatedDepth = shared(R_DEPTH + g.toggle);
    pd.dilatedMotionVectors = shared(R_MV + g.toggle);
    pd.reconstructedPrevDepth = shared(R_PREV + g.toggle);
    pd.cameraUp[1] = pd.cameraRight[0] = pd.cameraForward[2] = 1.0f;   // (only checked for being there, SDK 1.1.4)
    FfxErrorCode e = ffxFrameInterpolationPrepare(&g.fi, &pd);
    if (e != FFX_OK) {
        FLOG("the SDK's prepare failed (%#x): frame generation off for this run", (unsigned)e);
        g.failed = true;
        return 0;
    }
    g.reset = s->reset || !g.chain || resized;
    g.prepared = true;
    return 1;
}

static bool hudless_pipeline(void) {
    if (hd.tried) return hd.ok;
    hd.tried = true;
    hd.push = (PFN_vkCmdPushDescriptorSetKHR)vk.vkGetDeviceProcAddr(vkc.device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL,
                                           VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, 1, &b};
    VkPipelineLayoutCreateInfo lci = {};
    lci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, lci.setLayoutCount = 1, lci.pSetLayouts = &hd.dsl;
    VkShaderModuleCreateInfo vmi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof fg_fullscreen_spv, fg_fullscreen_spv};
    VkShaderModuleCreateInfo fmi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof fg_hudless_spv, fg_hudless_spv};
    VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    bool ok = hd.push && vk.vkCreateDescriptorSetLayout(vkc.device, &dci, NULL, &hd.dsl) == VK_SUCCESS &&
              vk.vkCreatePipelineLayout(vkc.device, &lci, NULL, &hd.layout) == VK_SUCCESS &&
              vk.vkCreateShaderModule(vkc.device, &vmi, NULL, &vs) == VK_SUCCESS && vk.vkCreateShaderModule(vkc.device, &fmi, NULL, &fs) == VK_SUCCESS;
    if (ok) {
        VkPipelineShaderStageCreateInfo st[2] = {};
        st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        st[0].stage = VK_SHADER_STAGE_VERTEX_BIT, st[0].module = vs, st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, st[1].module = fs;
        st[0].pName = st[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState ba = {};
        ba.colorWriteMask = 0xf;
        VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cbs.attachmentCount = 1, cbs.pAttachments = &ba;
        VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT};
        VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
        VkFormat f = VK_FORMAT_R8G8B8A8_SRGB;
        VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        ri.colorAttachmentCount = 1, ri.pColorAttachmentFormats = &f;
        VkGraphicsPipelineCreateInfo gi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri};
        gi.stageCount = 2, gi.pStages = st, gi.pVertexInputState = &vi, gi.pInputAssemblyState = &ia, gi.pViewportState = &vp;
        gi.pRasterizationState = &rs, gi.pMultisampleState = &ms, gi.pColorBlendState = &cbs, gi.pDynamicState = &ds, gi.layout = hd.layout;
        ok = vk.vkCreateGraphicsPipelines(vkc.device, VK_NULL_HANDLE, 1, &gi, NULL, &hd.pipe) == VK_SUCCESS;
    }
    if (vs) vk.vkDestroyShaderModule(vkc.device, vs, NULL);
    if (fs) vk.vkDestroyShaderModule(vkc.device, fs, NULL);
    if (!ok) FLOG("the copy of the picture before the HUD could not be set up: frame generation off for this run"), g.failed = true;
    return hd.ok = ok;
}

extern "C" int vk_fg_hudless(VkCommandBuffer cb, VkImage src, VkImageView view, VkFormat fmt, uint32_t w, uint32_t h) {
    if (!g.prepared || g.failed || w != g.cfg.dw || h != g.cfg.dh || !hudless_pipeline() || !images_for(cb, w, h)) return 0;
    VkImageCopy cp = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
    if (fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_R8G8B8A8_SRGB) {   // display bytes already
        vk.vkCmdCopyImage(cb, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, g.hl[g.k].img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
        full_barrier(cb);
        return g.hl_ok = true;
    }
    VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = g.hl_srgb.view, ca.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {w, h}}, ri.layerCount = 1, ri.colorAttachmentCount = 1, ri.pColorAttachments = &ca;
    vk.vkCmdBeginRendering(cb, &ri);
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, hd.pipe);
    VkViewport v = {0, 0, (float)w, (float)h, 0, 1};
    VkRect2D sc = {{0, 0}, {w, h}};
    vk.vkCmdSetViewportWithCount(cb, 1, &v);
    vk.vkCmdSetScissorWithCount(cb, 1, &sc);
    VkDescriptorImageInfo ii = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    wr.descriptorCount = 1, wr.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, wr.pImageInfo = &ii;
    hd.push(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, hd.layout, 0, 1, &wr);
    vk.vkCmdDraw(cb, 3, 1, 0, 0);
    vk.vkCmdEndRendering(cb);
    full_barrier(cb);
    vk.vkCmdCopyImage(cb, g.hl_srgb.img, VK_IMAGE_LAYOUT_GENERAL, g.hl[g.k].img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    full_barrier(cb);
    return g.hl_ok = true;
}
extern "C" int vk_fg_ready(void) { return g.prepared && g.hl_ok && !g.failed; }

// The backend reuses its descriptor sets and destroys its image views FFX_MAX_QUEUED_FRAMES dispatches later without knowing
// the GPU (as vk_fsr3.cpp wait_ring): the submission that many back must be done
static void wait_ring(void) {
    uint64_t sub = vkb_fence_submitted();
    if (g.ring_n >= FFX_MAX_QUEUED_FRAMES - 1) {
        uint64_t back = g.ring[(g.ring_n + 1) % FFX_MAX_QUEUED_FRAMES];
        if (back && back <= sub && vkb_fence_completed() < back) {
            if (!g.waits++) FLOG("waiting for the submission of a frame %d back", FFX_MAX_QUEUED_FRAMES - 1);
            vkb_fence_wait(back, 2000000000ull);
        }
    }
    g.ring[g.ring_n++ % FFX_MAX_QUEUED_FRAMES] = sub + 1;
}

extern "C" VkImage vk_fg_generate(VkCommandBuffer cb, VkImage win, VkFormat fmt, uint32_t w, uint32_t h) {
    if (!vk_fg_ready()) return VK_NULL_HANDLE;
    if (fmt != g.cfg.fmt || w != g.cfg.dw || h != g.cfg.dh) {
        g.win_fmt = fmt;   // the next frame's contexts are made for it
        static int said;
        if (said++ < 4) FLOG("the finished picture is %ux%u format %d, the upscaled one %ux%u: no frame made", w, h, (int)fmt, g.cfg.dw, g.cfg.dh);
        return VK_NULL_HANDLE;
    }
    wait_ring();
    VkImage hl = g.hl[g.k].img, out = g.out[g.k].img;
    FfxResource hudless = res(hl, VK_FORMAT_R8G8B8A8_UNORM, w, h, false, L"FG_HudlessColor");
    FfxOpticalflowDispatchDescription od = {};
    od.commandList = ffxGetCommandListVK(cb);
    od.color = hudless;
    od.reset = g.reset;
    od.backbufferTransferFunction = FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
    od.opticalFlowVector = shared(R_OF_VECTOR);
    od.opticalFlowSCD = shared(R_OF_SCD);
    FfxErrorCode e = ffxOpticalflowContextDispatch(&g.of, &od);
    if (e == FFX_OK) {
        FfxFrameInterpolationDispatchDescription dd = {};
        dd.commandList = od.commandList;
        dd.displaySize = {w, h};
        dd.renderSize = {g.rw, g.rh};
        dd.currentBackBuffer = res(win, fmt, w, h, false, L"FG_Color");
        dd.currentBackBuffer_HUDLess = hudless;
        dd.output = res(out, VK_FORMAT_R8G8B8A8_UNORM, w, h, true, L"FG_Output");
        dd.interpolationRect = {0, 0, (int)w, (int)h};
        dd.opticalFlowVector = od.opticalFlowVector;
        dd.opticalFlowSceneChangeDetection = od.opticalFlowSCD;
        dd.opticalFlowBufferSize = {w / 8, h / 8};
        dd.opticalFlowScale = {1.0f / (float)w, 1.0f / (float)h};
        dd.opticalFlowBlockSize = 8;
        dd.cameraNear = g.near_z, dd.cameraFar = g.far_z, dd.cameraFovAngleVertical = g.fov_y;
        dd.viewSpaceToMetersFactor = 1;
        dd.frameTimeDelta = g.dt_ms;
        dd.reset = g.reset;
        dd.backBufferTransferFunction = FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
        dd.minMaxLuminance[1] = 1.0f;
        dd.frameID = g.frame_id;
        dd.dilatedDepth = shared(R_DEPTH + g.toggle);
        dd.dilatedMotionVectors = shared(R_MV + g.toggle);
        dd.reconstructedPrevDepth = shared(R_PREV + g.toggle);
        e = ffxFrameInterpolationDispatch(&g.fi, &dd);
    }
    full_barrier(cb);
    if (e != FFX_OK) {
        FLOG("the SDK's optical flow or interpolation failed (%#x): frame generation off for this run", (unsigned)e);
        g.failed = true;
        return VK_NULL_HANDLE;
    }
    g.gen_ok = true;
    if (!g.gens++) FLOG("first frame made: %ux%u from a %ux%u scene", w, h, g.rw, g.rh);
    g.resets += g.reset;
    return g.reset ? VK_NULL_HANDLE : out;   // without history there is nothing in between to show
}

extern "C" void vk_fg_end(void) {
    if (g.prepared && !g.gen_ok) g.skipped++;
    if (g.hl_ok) g.k ^= 1;
    g.chain = g.gen_ok;   // a frame without one breaks the chain: the next starts over
    g.prepared = g.hl_ok = g.gen_ok = false;
    if (g.gens >= g.logged + 1800) {
        g.logged = g.gens;
        FLOG("%llu frames made (%llu after a cut or a gap, not shown), %llu left out", (unsigned long long)g.gens, (unsigned long long)g.resets,
             (unsigned long long)g.skipped);
    }
}

extern "C" void vk_fg_release(void) {
    if (!vkc.device || (!g.live && !g.scratch_shared && !g.hl_srgb.img && !hd.tried)) return;
    vk.vkDeviceWaitIdle(vkc.device);
    sdk_destroy();
    images_free();
    if (hd.pipe) vk.vkDestroyPipeline(vkc.device, hd.pipe, NULL);
    if (hd.layout) vk.vkDestroyPipelineLayout(vkc.device, hd.layout, NULL);
    if (hd.dsl) vk.vkDestroyDescriptorSetLayout(vkc.device, hd.dsl, NULL);
    hd = {};
}
