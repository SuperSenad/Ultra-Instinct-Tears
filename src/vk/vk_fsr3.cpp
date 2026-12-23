// [UIT 0487] AMD FSR 3.1 temporal upscaler (see vk_fsr3.h).
//
// Ported from totk-pc-recomp (https://github.com/valentderah/totk-pc-recomp @ 889da4e, MIT, Copyright (c) 2026
// Valiantsin Dzerakh) runtime/vk_fsr3.cpp and the blob lookup of its runtime/vk_fg.cpp, which in turn port Savage Wind
// (https://github.com/Revivedx/SavageWindRecomp @ bf6146c, MIT) runtime/nvn/vulkan/fsr3.cpp: the context with the three
// images FSR 3.1 has the application own (dilated depth and motion vectors, the previous frame's nearest depth), the
// resource wrapping and the dispatch parameters. The SDK subset and its shaders are under third_party/FidelityFX
// (README.md there; AMD's notice in LICENSE.txt).
//
// What differs here: this game's Vulkan functions come from the loader at run time (src/vk/vk.c), so the few instance
// functions the backend calls by name are provided below; the colour may be display colour or linear light (the HDR
// variant of the game's upscale), so the context is made for the kind in use; the rings are guarded with this
// renderer's own submission timeline (src/gfx/backend_vk.c).
#include "vk_fsr3.h"
#include "vk_fg.h"   // [UIT 0574] its shaders come through the same lookup

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <malloc.h>
#endif

#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include <ffx_shader_blobs.h>

extern "C" {
#include "../runtime/logline.h"
uint64_t vkb_fence_submitted(void);
uint64_t vkb_fence_completed(void);
void vkb_fence_wait(uint64_t value, uint64_t timeout_ns);
}
#define FLOG(...) uit_logline("[totk-fsr3] " __VA_ARGS__)

// The shaders: compiled to SPIR-V from the SDK's GLSL (one permutation per pass: HDR input, render-size motion vectors
// without jitter, depth not inverted; 32-bit and 16-bit floats) in place of the SDK's FidelityFX_SC permutation tables
#include "ffx_fsr3upscaler_vk.h"

enum { FU_PERM_FP16 = 1 << 7 };  // ffx_fsr3upscaler_private.h FSR3UPSCALER_SHADER_PERMUTATION_ALLOW_FP16

// ---- the instance functions the backend calls by name (VK_NO_PROTOTYPES elsewhere: the loader's, through vk.*)
extern "C" {
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice p, VkPhysicalDeviceProperties *o) { vk.vkGetPhysicalDeviceProperties(p, o); }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice p, VkPhysicalDeviceProperties2 *o) { vk.vkGetPhysicalDeviceProperties2(p, o); }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *o) { vk.vkGetPhysicalDeviceFeatures2(p, o); }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties *o) { vk.vkGetPhysicalDeviceMemoryProperties(p, o); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice d, const VkBufferCreateInfo *ci, const VkAllocationCallbacks *a, VkBuffer *o) {
    return vk.vkCreateBuffer(d, ci, a, o);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *name) { return vk.vkGetDeviceProcAddr(d, name); }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice p, VkPhysicalDeviceFeatures *o) {
    VkPhysicalDeviceFeatures2 f2 = {};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    vk.vkGetPhysicalDeviceFeatures2(p, &f2);
    *o = f2.features;
}
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char *l, uint32_t *n, VkExtensionProperties *o) {
    return vk.vkEnumerateDeviceExtensionProperties(p, l, n, o);
}
}

static struct {
    bool live, failed, fp16;
    int hdr;
    FfxFsr3UpscalerContext ctx;
    FfxInterface iface;
    void *scratch;
    FfxUInt32 shared_id;
    FfxResourceInternal shared[3];
    uint32_t ow, oh;
    uint64_t ring[FFX_MAX_QUEUED_FRAMES];   // the submission each of the last dispatches went into (wait_ring)
    uint32_t n;
    uint64_t waits;
} F;

extern "C" int vk_fsr3_blob(uint32_t pass, uint32_t options, void *out) {
    if (pass >= sizeof ffx_fu_blobs[0] / sizeof ffx_fu_blobs[0][0] || !ffx_fu_blobs[0][pass].data) return 0;
    int half = (options & FU_PERM_FP16) && F.fp16;   // the 16-bit version where the SDK asks and the device has it
    memcpy(out, &ffx_fu_blobs[half][pass], sizeof(FfxShaderBlob));
    return 1;
}
extern "C" FfxErrorCode ffxGetPermutationBlobByIndex(FfxEffect effect, FfxPass pass, FfxBindStage, uint32_t options, FfxShaderBlob *out) {
    if (effect == FFX_EFFECT_FSR3UPSCALER && vk_fsr3_blob(pass, options, out)) return FFX_OK;
    if (vk_fg_blob(effect, pass, options, out)) return FFX_OK;
    FLOG("no shader for effect %d pass %d", (int)effect, (int)pass);
    return FFX_ERROR_INVALID_ARGUMENT;
}
extern "C" FfxErrorCode ffxIsWave64(FfxEffect, uint32_t, bool &wave64) {
    wave64 = false;   // (wave32 blobs only: the backend then asks for no subgroup size)
    return FFX_OK;
}
// the backend's hook into its frame interpolation swapchain, which is not built
FfxErrorCode ffxSetFrameGenerationConfigToSwapchainVK(FfxFrameGenerationConfig const *) { return FFX_OK; }

// The backend calls a few device functions unchecked: the debug labels (an instance extension enabled only with
// validation) and vkGetBufferMemoryRequirements2KHR (core since 1.1 without the suffix)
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

static void message(FfxMsgType type, const wchar_t *msg) {
    static int n;
    if (n++ >= 32) return;
    char buf[512];
    snprintf(buf, sizeof buf, "%ls", msg);
    FLOG("SDK %s: %s", type == FFX_MESSAGE_TYPE_ERROR ? "error" : "warning", buf);
}

static void destroy(void) {   // the device is idle or the context never recorded anything
    if (F.live) {
        for (int i = 0; i < 3; i++) F.iface.fpDestroyResource(&F.iface, F.shared[i], F.shared_id);
        F.iface.fpDestroyBackendContext(&F.iface, F.shared_id);
        ffxFsr3UpscalerContextDestroy(&F.ctx);
    }
    scratch_free(F.scratch);
    F.scratch = nullptr;
    F.live = false;
}

static int fp16_usable(VkPhysicalDevice phys) {
    VkPhysicalDeviceVulkan12Features f12 = {};
    f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    VkPhysicalDeviceFeatures2 f2 = {};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &f12;
    vk.vkGetPhysicalDeviceFeatures2(phys, &f2);
    return f12.shaderFloat16 && f2.features.shaderInt16;
}

#define TRY(x, what)                                                                                   \
    do {                                                                                               \
        FfxErrorCode e_ = (x);                                                                         \
        if (e_ != FFX_OK) {                                                                            \
            FLOG("%s failed (%#x) at %ux%u: FSR 3.1 off for this run", what, (unsigned)e_, ow, oh);   \
            return false;                                                                              \
        }                                                                                              \
    } while (0)

static bool create(uint32_t ow, uint32_t oh, int hdr) {
    enum { CONTEXTS = FFX_FSR3UPSCALER_CONTEXT_COUNT + 1 };   // (+ the shared images')
    size_t n = (ffxGetScratchMemorySizeVK(vkc.gpu, CONTEXTS) + 255) & ~(size_t)255;
    if (!(F.scratch = scratch_alloc(n))) {
        FLOG("no memory for the backend (%zu bytes): FSR 3.1 off for this run", n);
        return false;
    }
    VkDeviceContext dc = {vkc.device, vkc.gpu, device_proc};
    FfxFsr3UpscalerContextDescription cd = {};
    TRY(ffxGetInterfaceVK(&cd.backendInterface, ffxGetDeviceVK(&dc), F.scratch, n, CONTEXTS), "the backend");
    // render-size motion vectors without the jitter (the defaults), standard depth with a finite far plane;
    // TOTK_FSR3_DEBUG=1: the SDK's checks of the inputs, in the log
    const char *dbg = getenv("TOTK_FSR3_DEBUG");
    cd.flags = (hdr ? FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE : 0) | FFX_FSR3UPSCALER_ENABLE_DYNAMIC_RESOLUTION |
               (dbg && dbg[0] == '1' ? FFX_FSR3UPSCALER_ENABLE_DEBUG_CHECKING : 0);
    cd.maxRenderSize = {ow, oh};
    cd.maxUpscaleSize = {ow, oh};
    cd.fpMessage = message;
    TRY(ffxFsr3UpscalerContextCreate(&F.ctx, &cd), "context creation");
    F.iface = cd.backendInterface;
    F.live = true;
    FfxFsr3UpscalerSharedResourceDescriptions sd = {};
    TRY(ffxFsr3UpscalerGetSharedResourceDescriptions(&F.ctx, &sd), "the shared images' descriptions");
    TRY(F.iface.fpCreateBackendContext(&F.iface, FFX_EFFECT_SHAREDRESOURCES, nullptr, &F.shared_id), "the shared context");
    const FfxCreateResourceDescription *rd[3] = {&sd.dilatedDepth, &sd.dilatedMotionVectors, &sd.reconstructedPrevNearestDepth};
    for (int i = 0; i < 3; i++) TRY(F.iface.fpCreateResource(&F.iface, rd[i], F.shared_id, &F.shared[i]), "a shared image");
    F.ow = ow, F.oh = oh, F.n = 0, F.hdr = hdr;
    memset(F.ring, 0, sizeof F.ring);
    FfxEffectMemoryUsage mu = {};
    ffxFsr3UpscalerContextGetGpuMemoryUsage(&F.ctx, &mu);
    FLOG("FSR 3.1 context up to %ux%u (%s, %s floats), %.1f MiB", ow, oh, hdr ? "HDR" : "display colour",
         F.fp16 ? "16-bit" : "32-bit", (double)mu.totalUsageInBytes / 1048576.0);
    return true;
}

// An image as the SDK sees it: every one is in GENERAL, which the backend takes both states as
static FfxResource res(VkImage img, VkFormat f, uint32_t w, uint32_t h, bool write, const wchar_t *name) {
    VkImageCreateInfo ci = {};
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = f;
    ci.extent = {w, h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (write ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    return ffxGetResourceVK((void *)img, ffxGetImageResourceDescriptionVK(img, ci, write ? FFX_RESOURCE_USAGE_UAV : FFX_RESOURCE_USAGE_READ_ONLY),
                            name, write ? FFX_RESOURCE_STATE_UNORDERED_ACCESS : FFX_RESOURCE_STATE_GENERIC_READ);
}

// The backend reuses its descriptor sets, constants and image views FFX_MAX_QUEUED_FRAMES dispatches later without
// knowing the GPU. The dispatch that many back went into a submission; if the GPU has not finished it, wait (counted).
// Only a submission already handed to the GPU is waited for (never the one being recorded).
static void wait_ring(void) {
    uint64_t sub = vkb_fence_submitted();
    if (F.n >= FFX_MAX_QUEUED_FRAMES - 1) {
        uint64_t back = F.ring[(F.n + 1) % FFX_MAX_QUEUED_FRAMES];
        if (back && back <= sub && vkb_fence_completed() < back) {
            if (!F.waits++) FLOG("waiting for the submission of a dispatch %d back (more frames in flight than the SDK's rings hold)", FFX_MAX_QUEUED_FRAMES - 1);
            vkb_fence_wait(back, 2000000000ull);
        }
    }
    F.ring[F.n % FFX_MAX_QUEUED_FRAMES] = sub + 1;   // this dispatch goes into the next submission
}

extern "C" int fsr3_failed(void) { return F.failed; }

extern "C" int fsr3_dispatch(VkCommandBuffer cb, const Fsr3Frame *f) {
    if (F.failed) return 0;
    int hdr = f->hdr != 0;
    if (!F.live || f->ow != F.ow || f->oh != F.oh || hdr != F.hdr) {
        if (F.live) {
            vk.vkDeviceWaitIdle(vkc.device);
            destroy();
        }
        // 32-bit shaders: this renderer's device does not enable shaderFloat16 / shaderInt16, which the 16-bit ones
        // declare (fp16_usable says whether the GPU could)
        F.fp16 = false;
        static int said;
        if (!said++ && fp16_usable(vkc.gpu)) FLOG("32-bit shaders (the device is made without 16-bit float support)");
        if (!create(f->ow, f->oh, hdr)) {
            destroy();
            F.failed = true;
            return 0;
        }
    }
    if (f->w > F.ow || f->h > F.oh) {
        FLOG("a %ux%u scene is larger than the %ux%u output: FSR 3.1 off for this run", f->w, f->h, F.ow, F.oh);
        F.failed = true;
        return 0;
    }
    wait_ring();
    FfxFsr3UpscalerDispatchDescription dd = {};
    dd.commandList = ffxGetCommandListVK(cb);
    dd.color = res(f->color, f->color_format, f->w, f->h, false, L"FSR3_Color");
    dd.depth = res(f->depth, VK_FORMAT_D32_SFLOAT, f->w, f->h, false, L"FSR3_Depth");
    dd.motionVectors = res(f->mv, VK_FORMAT_R16G16_SFLOAT, f->w, f->h, false, L"FSR3_MotionVectors");
    dd.output = res(f->out, VK_FORMAT_R16G16B16A16_SFLOAT, f->ow, f->oh, true, L"FSR3_Output");
    dd.dilatedDepth = F.iface.fpGetResource(&F.iface, F.shared[0]);
    dd.dilatedMotionVectors = F.iface.fpGetResource(&F.iface, F.shared[1]);
    dd.reconstructedPrevNearestDepth = F.iface.fpGetResource(&F.iface, F.shared[2]);
    dd.jitterOffset = {f->jx, f->jy};
    dd.motionVectorScale = {1.0f, 1.0f};   // render pixels already
    dd.renderSize = {f->w, f->h};
    dd.upscaleSize = {f->ow, f->oh};
    dd.enableSharpening = f->sharpness > 0.0f;
    dd.sharpness = f->sharpness > 1.0f ? 1.0f : f->sharpness;
    dd.frameTimeDelta = f->dt_ms > 0 ? f->dt_ms : 16.7f;
    dd.preExposure = 1.0f;
    dd.reset = f->reset != 0;
    dd.cameraNear = f->near_z;
    dd.cameraFar = f->far_z;
    dd.cameraFovAngleVertical = f->fov_y;
    dd.viewSpaceToMetersFactor = 1.0f;
    const char *view = getenv("TOTK_FSR3_VIEW");   // =1: FSR's own debug view of its inputs and state
    if (view && view[0] == '1') dd.flags |= FFX_FSR3UPSCALER_DISPATCH_DRAW_DEBUG_VIEW;
    FfxErrorCode e = ffxFsr3UpscalerContextDispatch(&F.ctx, &dd);
    F.n++;
    if (e != FFX_OK) {
        FLOG("dispatch failed (%#x) at %ux%u -> %ux%u: FSR 3.1 off for this run", (unsigned)e, f->w, f->h, f->ow, f->oh);
        F.failed = true;
        return 0;
    }
    return 1;
}

extern "C" void fsr3_release(void) {
    if (!vkc.device || (!F.live && !F.scratch)) return;
    vk.vkDeviceWaitIdle(vkc.device);
    if (F.waits) FLOG("%llu dispatches waited for an earlier one's submission", (unsigned long long)F.waits);
    destroy();
}
