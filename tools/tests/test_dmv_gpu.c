// [UIT 0473] TOTK_DLSS_DRAW_MV on a Vulkan device (SwiftShader will do): synthetic scenes drawn twice by a stand-in game
// vertex shader given the position store (vkb_spv_pos_store), slots and pairs from vkb_dmv.h, the redraw
// (src/vk/shaders/dmv_redraw.*) and the merge in dlss_mv.comp. The reference is each pixel's motion computed from the
// objects' own last-frame transforms (tools/tests/shaders/dmv_scene.*). Checked:
//   - a rigid moving cube, a skinned two-bone bar, swaying instanced grass, a static cube: per-draw motion = reference
//     (and the camera-only motion is wrong on the moving ones);
//   - this frame jittered by a sub-pixel viewport shift: the motion carries no jitter;
//   - a draw new this frame (no pair) and a paired draw that was not drawn this frame (its slot header is stale): the
//     camera motion stays;
//   - both shapes of position output (gl_PerVertex member, plain variable) validate (spirv-val, when on PATH);
//   - the cost on this device: a 32k-triangle mesh drawn without and with the store, and redrawn.
// cc -O2 -Isrc/vk -Isrc/gfx -Itools/tests -I<Vulkan-Headers>/include tools/tests/test_dmv_gpu.c src/gfx/vkb_spv.c -ldl -lm -o /tmp/t/dmvgpu && VK_ICD_FILENAMES=/opt/google/chrome/vk_swiftshader_icd.json /tmp/t/dmvgpu
// No Vulkan device or a missing feature: "SKIP" and exit 0.
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "dlss_mv_spv.h"
#include "dmv_spv.h"
#include "dmv_test_spv.h"
#include "vkb_dmv.h"
#include "vkb_spv.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define FNS(X) X(vkCreateInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFeatures2) \
    X(vkGetPhysicalDeviceProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define DFNS(X) X(vkGetDeviceQueue) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkBindImageMemory) \
    X(vkCreateImageView) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateShaderModule) \
    X(vkCreateDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkCreateComputePipelines) X(vkCreateGraphicsPipelines) X(vkCreateSampler) \
    X(vkCreateDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) \
    X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) X(vkCmdCopyImageToBuffer) X(vkCmdBindPipeline) \
    X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdDispatch) X(vkQueueSubmit) X(vkQueueWaitIdle) X(vkResetCommandBuffer) \
    X(vkCmdBeginRendering) X(vkCmdEndRendering) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdSetPrimitiveTopology) X(vkCmdBindVertexBuffers) \
    X(vkCmdBindIndexBuffer) X(vkCmdDraw) X(vkCmdDrawIndexed) X(vkGetBufferDeviceAddress)
#define DECL(n) static PFN_##n n;
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
FNS(DECL) DFNS(DECL)

static VkDevice dev; static VkQueue q; static VkPhysicalDeviceMemoryProperties memp; static VkCommandBuffer cb;
enum { W = 192, H = 128 };

static uint32_t mtype(uint32_t bits, VkMemoryPropertyFlags f) {
    for (uint32_t i = 0; i < memp.memoryTypeCount; i++) if ((bits >> i & 1) && (memp.memoryTypes[i].propertyFlags & f) == f) return i;
    return 0;
}
typedef struct { VkImage img; VkImageView view; VkFormat f; } img_t;
static img_t mkimg(VkFormat f, VkImageUsageFlags u, VkImageAspectFlags asp) {
    img_t t = {0}; t.f = f;
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {W, H, 1}, .mipLevels = 1,
        .arrayLayers = 1, .samples = 1, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    if (vkCreateImage(dev, &ci, NULL, &t.img)) { printf("image format %d refused\n", (int)f); exit(1); }
    VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, t.img, &r);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = mtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    VkDeviceMemory m; vkAllocateMemory(dev, &ai, NULL, &m); vkBindImageMemory(dev, t.img, m, 0);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t.img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f,
                                .subresourceRange = {asp, 0, 1, 0, 1}};
    vkCreateImageView(dev, &vi, NULL, &t.view);
    return t;
}
typedef struct { VkBuffer b; void *p; VkDeviceAddress a; } buf_t;
static buf_t mkbuf(VkDeviceSize n, VkBufferUsageFlags u) {
    buf_t b = {0}; VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u};
    vkCreateBuffer(dev, &ci, NULL, &b.b);
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, b.b, &r);
    VkMemoryAllocateFlagsInfo fl = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, (u & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ? &fl : NULL, r.size,
                               mtype(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory m; vkAllocateMemory(dev, &ai, NULL, &m); vkBindBufferMemory(dev, b.b, m, 0);
    vkMapMemory(dev, m, 0, n, 0, &b.p);
    memset(b.p, 0, n);
    if (u & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) { VkBufferDeviceAddressInfo ad = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b.b}; b.a = vkGetBufferDeviceAddress(dev, &ad); }
    return b;
}
static void begin(void) { vkResetCommandBuffer(cb, 0); VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkBeginCommandBuffer(cb, &bi); }
static void submit(void) { vkEndCommandBuffer(cb); VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb}; vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE); vkQueueWaitIdle(q); }
static void layout(img_t *t, VkImageLayout from, VkImageLayout to) {
    VkImageAspectFlags asp = t->f == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = t->img,
        .subresourceRange = {asp, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static void membar(void) {
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}
static float half2f(uint16_t h) {
    int e = h >> 10 & 31, m = h & 1023; float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexpf((float)(m | 1024), e - 25);
    return h & 0x8000 ? -v : v;
}
static void readback(img_t *t, VkImageLayout l, void *out, int bpp) {
    buf_t s = mkbuf((VkDeviceSize)W * H * bpp, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    begin();
    membar();
    VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
    vkCmdCopyImageToBuffer(cb, t->img, l, s.b, 1, &r);
    submit();
    memcpy(out, s.p, (size_t)W * H * bpp);
}
static VkShaderModule module(const uint32_t *code, size_t size) {
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE; vkCreateShaderModule(dev, &mi, NULL, &m);
    return m;
}
static int spirv_val(const uint32_t *w, size_t n, const char *name) {   // 1 valid, 0 invalid, -1 no spirv-val
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) return -1;
    char path[64]; snprintf(path, sizeof path, "/tmp/dmv_%s.spv", name);
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    fwrite(w, 4, n, f); fclose(f);
    char cmd[160]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s", path);
    return system(cmd) == 0;
}

// ---- math (column-major 4x4, GL-style projection)
typedef struct { float m[16]; } mat4;
static mat4 mul(mat4 a, mat4 b) { mat4 r; for (int c = 0; c < 4; c++) for (int i = 0; i < 4; i++) { float s = 0; for (int k = 0; k < 4; k++) s += a.m[k * 4 + i] * b.m[c * 4 + k]; r.m[c * 4 + i] = s; } return r; }
static mat4 ident(void) { mat4 r = {{0}}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
static mat4 trans(float x, float y, float z) { mat4 r = ident(); r.m[12] = x; r.m[13] = y; r.m[14] = z; return r; }
static mat4 rotz(float a) { mat4 r = ident(); r.m[0] = cosf(a); r.m[1] = sinf(a); r.m[4] = -sinf(a); r.m[5] = cosf(a); return r; }
static mat4 roty(float a) { mat4 r = ident(); r.m[0] = cosf(a); r.m[2] = -sinf(a); r.m[8] = sinf(a); r.m[10] = cosf(a); return r; }
static mat4 persp(float fovy, float asp, float n, float f) {
    mat4 r = {{0}}; float t = 1.0f / tanf(fovy / 2);
    r.m[0] = t / asp; r.m[5] = t; r.m[10] = (f + n) / (n - f); r.m[11] = -1; r.m[14] = 2 * f * n / (n - f);
    return r;
}
static int inv4(const float *m, float *o) {   // general inverse (cofactors)
    float inv[16];
    inv[0] = m[5]*m[10]*m[15]-m[5]*m[11]*m[14]-m[9]*m[6]*m[15]+m[9]*m[7]*m[14]+m[13]*m[6]*m[11]-m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15]+m[4]*m[11]*m[14]+m[8]*m[6]*m[15]-m[8]*m[7]*m[14]-m[12]*m[6]*m[11]+m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15]-m[4]*m[11]*m[13]-m[8]*m[5]*m[15]+m[8]*m[7]*m[13]+m[12]*m[5]*m[11]-m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]+m[4]*m[10]*m[13]+m[8]*m[5]*m[14]-m[8]*m[6]*m[13]-m[12]*m[5]*m[10]+m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15]+m[1]*m[11]*m[14]+m[9]*m[2]*m[15]-m[9]*m[3]*m[14]-m[13]*m[2]*m[11]+m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15]-m[0]*m[11]*m[14]-m[8]*m[2]*m[15]+m[8]*m[3]*m[14]+m[12]*m[2]*m[11]-m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15]+m[0]*m[11]*m[13]+m[8]*m[1]*m[15]-m[8]*m[3]*m[13]-m[12]*m[1]*m[11]+m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14]-m[0]*m[10]*m[13]-m[8]*m[1]*m[14]+m[8]*m[2]*m[13]+m[12]*m[1]*m[10]-m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15]-m[1]*m[7]*m[14]-m[5]*m[2]*m[15]+m[5]*m[3]*m[14]+m[13]*m[2]*m[7]-m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15]+m[0]*m[7]*m[14]+m[4]*m[2]*m[15]-m[4]*m[3]*m[14]-m[12]*m[2]*m[7]+m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15]-m[0]*m[7]*m[13]-m[4]*m[1]*m[15]+m[4]*m[3]*m[13]+m[12]*m[1]*m[7]-m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]+m[0]*m[6]*m[13]+m[4]*m[1]*m[14]-m[4]*m[2]*m[13]-m[12]*m[1]*m[6]+m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11]+m[1]*m[7]*m[10]+m[5]*m[2]*m[11]-m[5]*m[3]*m[10]-m[9]*m[2]*m[7]+m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11]-m[0]*m[7]*m[10]-m[4]*m[2]*m[11]+m[4]*m[3]*m[10]+m[8]*m[2]*m[7]-m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]+m[0]*m[7]*m[9]+m[4]*m[1]*m[11]-m[4]*m[3]*m[9]-m[8]*m[1]*m[7]+m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10]-m[0]*m[6]*m[9]-m[4]*m[1]*m[10]+m[4]*m[2]*m[9]+m[8]*m[1]*m[6]-m[8]*m[2]*m[5];
    float det = m[0]*inv[0]+m[1]*inv[4]+m[2]*inv[8]+m[3]*inv[12];
    if (fabsf(det) < 1e-12f) return 0;
    for (int i = 0; i < 16; i++) o[i] = inv[i] / det;
    return 1;
}

// the scene shader's uniform block (std140) and the push constants
typedef struct { mat4 vp, pvp, m[2], pm[2]; float k[4], vpsz[4]; } scene_u;
typedef struct { uint32_t a[4], b[4]; } store_push;
typedef struct { uint32_t cur[2], prev[2], r[4], s[4]; float v[4], d[4]; } redraw_push;
typedef struct { float reproj[16]; int32_t size[2]; int32_t prev_valid, flags; float jitter[2], pad[2]; float gfit[4]; float gclear[4]; } mv_push;
_Static_assert(sizeof(redraw_push) == 80, "redraw push: dmv_redraw.vert");
_Static_assert(sizeof(mv_push) == 128, "mv_push");

// meshes in one vertex / index buffer
enum { MAXV = 70000, MAXI = 200000 };
static float *g_v; static uint16_t *g_i; static int g_nv, g_ni;
typedef struct { int first_index, nindex, base_vertex, nvert; } mesh;
static mesh box(float sx, float sy, float sz, int segs) {   // a box along y in segs pieces; weight (w) = height fraction
    mesh m = {g_ni, 0, g_nv, 0};
    for (int s = 0; s <= segs; s++) {
        float y = -sy + 2 * sy * s / segs, wt = (float)s / segs;
        float c[4][2] = {{-sx, -sz}, {sx, -sz}, {sx, sz}, {-sx, sz}};
        for (int k = 0; k < 4; k++) { float *v = &g_v[(g_nv + m.nvert) * 4]; v[0] = c[k][0]; v[1] = y; v[2] = c[k][1]; v[3] = wt; m.nvert++; }
    }
    for (int s = 0; s < segs; s++)
        for (int k = 0; k < 4; k++) {
            uint16_t a = (uint16_t)(s * 4 + k), b = (uint16_t)(s * 4 + (k + 1) % 4), c2 = (uint16_t)(a + 4), d = (uint16_t)(b + 4);
            uint16_t t[6] = {a, b, d, a, d, c2};
            for (int j = 0; j < 6; j++) g_i[g_ni++] = t[j];
        }
    uint16_t caps[12] = {0, 2, 1, 0, 3, 2, 0, 1, 2, 0, 2, 3};
    for (int j = 0; j < 6; j++) g_i[g_ni++] = caps[j];
    for (int j = 6; j < 12; j++) g_i[g_ni++] = (uint16_t)(caps[j] + segs * 4);
    m.nindex = g_ni - m.first_index;
    g_nv += m.nvert;
    return m;
}
static mesh grid(int n, float size) {   // n x n quads in the xy plane (the cost test)
    mesh m = {g_ni, 0, g_nv, 0};
    for (int y = 0; y <= n; y++) for (int x = 0; x <= n; x++) { float *v = &g_v[(g_nv + m.nvert++) * 4]; v[0] = size * ((float)x / n - 0.5f); v[1] = size * ((float)y / n - 0.5f); v[2] = 0; v[3] = 0; }
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        uint16_t a = (uint16_t)(y * (n + 1) + x), b = (uint16_t)(a + 1), c = (uint16_t)(a + n + 1), d = (uint16_t)(c + 1);
        uint16_t t[6] = {a, b, d, a, d, c};
        for (int j = 0; j < 6; j++) g_i[g_ni++] = t[j];
    }
    m.nindex = g_ni - m.first_index;
    g_nv += m.nvert;
    return m;
}
static mesh blade(void) {   // a thin quad from y 0 to 1 (non-indexed, 6 vertices)
    mesh m = {-1, 0, g_nv, 6};
    float q[6][2] = {{-0.05f, 0}, {0.05f, 0}, {0.03f, 1}, {-0.05f, 0}, {0.03f, 1}, {-0.03f, 1}};
    for (int k = 0; k < 6; k++) { float *v = &g_v[(g_nv + k) * 4]; v[0] = q[k][0]; v[1] = q[k][1]; v[2] = 0; v[3] = 0; }
    g_nv += 6;
    return m;
}

// one object of the scene
typedef struct {
    int id, mode, indexed, ninst, store_f1, in_f0, in_f1;
    mesh me;
    mat4 m[2][2];      // [frame][bone]
    dmv_out slot[2];
} obj;

int main(void) {
    void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) { printf("SKIP: no Vulkan loader\n"); return 0; }
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    VkInstance inst = VK_NULL_HANDLE;
#define GI(n) n = (PFN_##n)vkGetInstanceProcAddr(inst, #n);
    GI(vkCreateInstance)
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    if (vkCreateInstance(&ici, NULL, &inst)) { printf("SKIP: no Vulkan 1.3 instance\n"); return 0; }
    FNS(GI)
    uint32_t n = 1; VkPhysicalDevice gpu;
    if (vkEnumeratePhysicalDevices(inst, &n, &gpu) < 0 || !n) { printf("SKIP: no Vulkan device\n"); return 0; }
    VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(gpu, &props);
    vkGetPhysicalDeviceMemoryProperties(gpu, &memp);
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f13};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12};
    vkGetPhysicalDeviceFeatures2(gpu, &f2);
    if (props.apiVersion < VK_API_VERSION_1_3 || !f12.bufferDeviceAddress || !f2.features.vertexPipelineStoresAndAtomics || !f13.dynamicRendering) {
        printf("SKIP: the device lacks Vulkan 1.3, bufferDeviceAddress, vertexPipelineStoresAndAtomics or dynamicRendering\n");
        return 0;
    }
    VkPhysicalDeviceVulkan13Features e13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = VK_TRUE};
    VkPhysicalDeviceVulkan12Features e12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &e13, .bufferDeviceAddress = VK_TRUE};
    VkPhysicalDeviceFeatures2 e2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &e12};
    e2.features.vertexPipelineStoresAndAtomics = VK_TRUE;
    e2.features.shaderStorageImageExtendedFormats = f2.features.shaderStorageImageExtendedFormats;
    float prio = 1; VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &e2, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi};
    if (vkCreateDevice(gpu, &dci, NULL, &dev)) { printf("SKIP: no Vulkan device with those features\n"); return 0; }
#define GD(n) n = (PFN_##n)vkGetDeviceProcAddr(dev, #n);
    DFNS(GD)
    vkGetDeviceQueue(dev, 0, 0, &q);
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool pool; vkCreateCommandPool(dev, &pci, NULL, &pool);
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    vkAllocateCommandBuffers(dev, &cai, &cb);

    // ---- the store: both shapes of position output are rewritten and valid
    uint32_t *svs = NULL, *vvs = NULL; size_t nsvs = 0, nvvs = 0;
    CHECK(vkb_spv_pos_store(dmv_scene_vert, sizeof dmv_scene_vert / 4, &svs, &nsvs) == 1);
    CHECK(vkb_spv_pos_store(dmv_varpos_vert, sizeof dmv_varpos_vert / 4, &vvs, &nvvs) == 1);
    if (!svs || !vvs) { printf("test_dmv_gpu: the store was not added\n"); return 1; }
    int v1 = spirv_val(svs, nsvs, "scene"), v2 = spirv_val(vvs, nvvs, "varpos");
    if (v1 < 0) printf("note: spirv-val not on PATH, the rewritten modules are checked by the driver only\n");
    else { CHECK(v1 == 1); CHECK(v2 == 1); }
    {   // a module that already has a push constant block is left alone
        uint32_t *o = NULL; size_t on = 0;
        CHECK(vkb_spv_pos_store(dmv_scene_frag, sizeof dmv_scene_frag / 4, &o, &on) == 0);   // no vertex entry point / position
        CHECK(vkb_spv_pos_store(svs, nsvs, &o, &on) == 0);   // already has a push constant block
    }
    CHECK(module(vvs, nvvs * 4) != VK_NULL_HANDLE);
    if (v1 >= 0) {   // the vertex variants (integer inputs, default outputs) are made from the stored module: still valid
        uint32_t *o = NULL; size_t on = 0;
        const uint32_t *mods[2] = {svs, vvs}; size_t nmods[2] = {nsvs, nvvs};
        for (int m = 0; m < 2; m++) {
            if (vkb_spv_int_inputs(mods[m], nmods[m], 1, 1, &o, &on)) { CHECK(spirv_val(o, on, "int-variant") == 1); free(o); }
            if (vkb_spv_default_outputs(mods[m], nmods[m], 1u << 7, &o, &on)) { CHECK(spirv_val(o, on, "default-variant") == 1); free(o); }
            else CHECK(!"no default-output variant");
        }
    }

    // ---- resources
    g_v = calloc(MAXV * 4, sizeof *g_v); g_i = calloc(MAXI, sizeof *g_i);
    img_t depth = mkimg(VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    img_t ref = mkimg(VK_FORMAT_R32G32_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    img_t idimg = mkimg(VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    img_t dmv = mkimg(VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    img_t dpd = mkimg(VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    img_t dc[2] = {mkimg(VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT), mkimg(VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT)};
    img_t mvout = mkimg(VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    img_t mask = mkimg(VK_FORMAT_R16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    img_t cam = mkimg(VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    begin();
    layout(&depth, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    img_t *gen[] = {&ref, &idimg, &dmv, &dpd, &dc[0], &dc[1], &mvout, &mask, &cam};
    for (unsigned i = 0; i < sizeof gen / sizeof *gen; i++) layout(gen[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    submit();
    VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSampler samp; vkCreateSampler(dev, &si, NULL, &samp);
    uint32_t ualign = (uint32_t)props.limits.minUniformBufferOffsetAlignment, ustride = (sizeof(scene_u) + ualign - 1) / ualign * ualign;
    buf_t vb = mkbuf(MAXV * 16, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT), ib = mkbuf(MAXI * 2, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    buf_t instb = mkbuf(4096 * 16, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT), ub = mkbuf((VkDeviceSize)ustride * 64, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    const uint32_t CAP = 1u << 20;   // vec4 per half
    buf_t posb = mkbuf((VkDeviceSize)CAP * 2 * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);

    // ---- pipelines: the scene (stand-in game shader + store), the redraw, dlss_mv.comp
    VkDescriptorSetLayoutBinding sb = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo sdi = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &sb};
    VkDescriptorSetLayout sdsl; vkCreateDescriptorSetLayout(dev, &sdi, NULL, &sdsl);
    VkPushConstantRange spr = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(store_push)};
    VkPipelineLayoutCreateInfo sli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sdsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &spr};
    VkPipelineLayout spl; vkCreatePipelineLayout(dev, &sli, NULL, &spl);
    VkDescriptorSetLayoutBinding rb = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo rdi = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &rb};
    VkDescriptorSetLayout rdsl; vkCreateDescriptorSetLayout(dev, &rdi, NULL, &rdsl);
    VkPushConstantRange rpr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(redraw_push)};
    VkPipelineLayoutCreateInfo rli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &rdsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &rpr};
    VkPipelineLayout rpl; vkCreatePipelineLayout(dev, &rli, NULL, &rpl);
    VkDescriptorSetLayoutBinding mb[9];
    for (uint32_t i = 0; i < 9; i++) mb[i] = (VkDescriptorSetLayoutBinding){i, i == 0 || i == 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo mdi = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 9, .pBindings = mb};
    VkDescriptorSetLayout mdsl; vkCreateDescriptorSetLayout(dev, &mdi, NULL, &mdsl);
    VkPushConstantRange mpr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(mv_push)};
    VkPipelineLayoutCreateInfo mli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &mdsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &mpr};
    VkPipelineLayout mpl; vkCreatePipelineLayout(dev, &mli, NULL, &mpl);

    VkPipeline scene_p, redraw_p, mv_p;
    {
        VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = module(svs, nsvs * 4), .pName = "main"},
                                                 {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = module(dmv_scene_frag, sizeof dmv_scene_frag), .pName = "main"}};
        VkVertexInputBindingDescription vbd[2] = {{0, 16, VK_VERTEX_INPUT_RATE_VERTEX}, {1, 16, VK_VERTEX_INPUT_RATE_INSTANCE}};
        VkVertexInputAttributeDescription vad[2] = {{0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0}, {1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0}};
        VkPipelineVertexInputStateCreateInfo vis = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 2, .pVertexBindingDescriptions = vbd,
                                                    .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = vad};
        VkPipelineInputAssemblyStateCreateInfo ias = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
        VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
        VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = 1, .depthWriteEnable = 1, .depthCompareOp = VK_COMPARE_OP_LESS};
        VkPipelineColorBlendAttachmentState cba[2] = {{.colorWriteMask = 3}, {.colorWriteMask = 1}};
        VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 2, .pAttachments = cba};
        VkDynamicState dyn[3] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY};
        VkPipelineDynamicStateCreateInfo dys = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn};
        VkFormat cf[2] = {VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32_UINT};
        VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 2, .pColorAttachmentFormats = cf, .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT};
        VkGraphicsPipelineCreateInfo gi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, .stageCount = 2, .pStages = st, .pVertexInputState = &vis,
            .pInputAssemblyState = &ias, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds,
            .pColorBlendState = &cbs, .pDynamicState = &dys, .layout = spl};
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gi, NULL, &scene_p) == VK_SUCCESS);
        // the redraw: no vertex input; two targets; the scene depth read-only, LESS_OR_EQUAL; topology dynamic
        st[0].module = module(dmv_redraw_vert_spv, sizeof dmv_redraw_vert_spv);
        st[1].module = module(dmv_redraw_frag_spv, sizeof dmv_redraw_frag_spv);
        VkPipelineVertexInputStateCreateInfo none = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineDepthStencilStateCreateInfo ds2 = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = 1, .depthWriteEnable = 0, .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL};
        VkPipelineColorBlendAttachmentState cbb[2] = {{.colorWriteMask = 3}, {.colorWriteMask = 1}};
        cbs.pAttachments = cbb;
        dys.dynamicStateCount = 3;
        VkFormat cf2[2] = {VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R32_SFLOAT};
        ri.pColorAttachmentFormats = cf2;
        gi.pVertexInputState = &none; gi.pDepthStencilState = &ds2; gi.layout = rpl;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gi, NULL, &redraw_p) == VK_SUCCESS);
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module(dlss_mv_spv, sizeof dlss_mv_spv), .pName = "main"}, .layout = mpl};
        CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &mv_p) == VK_SUCCESS);
    }
    if (fails) { printf("test_dmv_gpu: %d failure(s) before drawing\n", fails); return 1; }
    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 32}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2}};
    VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 8, .poolSizeCount = 3, .pPoolSizes = ps};
    VkDescriptorPool dp; vkCreateDescriptorPool(dev, &dpi, NULL, &dp);
    VkDescriptorSet sset, rset, mset[2];
    VkDescriptorSetLayout ls[4] = {sdsl, rdsl, mdsl, mdsl};
    VkDescriptorSet *outs[4] = {&sset, &rset, &mset[0], &mset[1]};
    for (int i = 0; i < 4; i++) { VkDescriptorSetAllocateInfo dai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &ls[i]}; vkAllocateDescriptorSets(dev, &dai, outs[i]); }
    {
        VkDescriptorBufferInfo bi = {ub.b, 0, sizeof(scene_u)};
        VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sset, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .pBufferInfo = &bi};
        vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
        VkDescriptorImageInfo di = {samp, depth.view, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w2 = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = rset, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &di};
        vkUpdateDescriptorSets(dev, 1, &w2, 0, NULL);
        for (int f = 0; f < 2; f++) {   // frame f: prev depth dc[f ^ 1], this depth dc[f]
            VkDescriptorImageInfo ii[9] = {{samp, depth.view, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL}, {0, dc[f ^ 1].view, VK_IMAGE_LAYOUT_GENERAL},
                {0, mvout.view, VK_IMAGE_LAYOUT_GENERAL}, {0, dc[f].view, VK_IMAGE_LAYOUT_GENERAL}, {0, mask.view, VK_IMAGE_LAYOUT_GENERAL},
                {samp, depth.view, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL}, {0, cam.view, VK_IMAGE_LAYOUT_GENERAL}, {0, dmv.view, VK_IMAGE_LAYOUT_GENERAL},
                {0, dpd.view, VK_IMAGE_LAYOUT_GENERAL}};
            VkWriteDescriptorSet w3[9];
            for (uint32_t i = 0; i < 9; i++) w3[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = mset[f], .dstBinding = i, .descriptorCount = 1,
                .descriptorType = mb[i].descriptorType, .pImageInfo = &ii[i]};
            vkUpdateDescriptorSets(dev, 9, w3, 0, NULL);
        }
    }

    // ---- the scene
    obj o[8]; int no = 0;
    memset(o, 0, sizeof o);
    float t0 = 0.5f, t1 = 0.5f + 1.0f / 30;
    {   // A: rigid cube, moving right and turning
        obj *a = &o[no++]; a->id = 1; a->mode = 0; a->indexed = 1; a->ninst = 1; a->store_f1 = a->in_f0 = a->in_f1 = 1; a->me = box(0.45f, 0.45f, 0.45f, 1);
        a->m[0][0] = mul(trans(-1.6f, 0.3f, 0), roty(0.2f)); a->m[1][0] = mul(trans(-1.35f, 0.38f, 0.1f), roty(0.45f));
        // B: skinned bar, bone 1 bends about the bar's middle
        obj *b = &o[no++]; b->id = 2; b->mode = 1; b->indexed = 1; b->ninst = 1; b->store_f1 = b->in_f0 = b->in_f1 = 1; b->me = box(0.25f, 0.9f, 0.25f, 4);
        for (int f = 0; f < 2; f++) { b->m[f][0] = trans(0, 0.2f, 0); b->m[f][1] = mul(trans(0, 0.2f, 0), rotz(f ? -0.35f : -0.1f)); }
        // C: grass, 24 instances swaying (the shader's wind, by time)
        obj *c = &o[no++]; c->id = 3; c->mode = 2; c->indexed = 0; c->ninst = 24; c->store_f1 = c->in_f0 = c->in_f1 = 1; c->me = blade();
        for (int f = 0; f < 2; f++) c->m[f][0] = mul(trans(-2.2f, -1.9f, 0.5f), (mat4){{1.6f, 0, 0, 0, 0, 1.2f, 0, 0, 0, 0, 1.6f, 0, 0, 0, 0, 1}});
        // D: static cube
        obj *d = &o[no++]; d->id = 4; d->mode = 0; d->indexed = 1; d->ninst = 1; d->store_f1 = d->in_f0 = d->in_f1 = 1; d->me = box(0.4f, 0.4f, 0.4f, 1);
        d->m[0][0] = d->m[1][0] = mul(trans(1.7f, -0.2f, -0.5f), roty(0.6f));
        // E: a procedural quad that is new this frame (no pair), moving
        obj *e = &o[no++]; e->id = 5; e->mode = 3; e->indexed = 0; e->ninst = 1; e->store_f1 = e->in_f1 = 1; e->me = (mesh){-1, 0, 0, 6};
        e->m[0][0] = mul(trans(-1.0f, 1.45f, 0), (mat4){{0.8f, 0, 0, 0, 0, 0.6f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}});
        e->m[1][0] = mul(trans(-0.6f, 1.55f, 0), (mat4){{0.8f, 0, 0, 0, 0, 0.6f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}});
        // F: paired by the CPU, but this frame's draw did not store (as a draw the recording skipped): a stale header
        obj *g = &o[no++]; g->id = 6; g->mode = 0; g->indexed = 1; g->ninst = 1; g->store_f1 = 0; g->in_f0 = g->in_f1 = 1; g->me = box(0.3f, 0.3f, 0.3f, 1);
        g->m[0][0] = trans(1.3f, 1.2f, 0); g->m[1][0] = trans(1.6f, 1.25f, 0);
        for (int i = 0; i < 24; i++) { float *iv = (float *)instb.p + i * 4; iv[0] = (float)(i % 12) * 0.22f; iv[1] = 0; iv[2] = (float)(i / 12) * -0.3f; iv[3] = (float)i * 0.7f; }
    }
    memcpy(vb.p, g_v, (size_t)g_nv * 16); memcpy(ib.p, g_i, (size_t)g_ni * 2);
    mat4 proj = persp(1.0f, (float)W / H, 0.5f, 100.0f);
    mat4 view[2] = {mul(roty(0.0f), trans(0, 0, -6.0f)), mul(roty(-0.03f), trans(-0.12f, -0.05f, -5.9f))};
    mat4 vp[2] = {mul(proj, view[0]), mul(proj, view[1])};
    float jit[2][2] = {{0, 0}, {0.37f, -0.21f}};
    static dmv_state ds;
    dmv_init(&ds, CAP);
    for (int f = 0; f < 2; f++) {
        dmv_frame_begin(&ds);
        for (int i = 0; i < no; i++) {
            obj *b = &o[i];
            if (!(f ? b->in_f1 : b->in_f0)) continue;
            dmv_in in = {.vs = 1, .fs = 2, .ibuf = b->indexed ? 0x1000u + (uint64_t)b->me.first_index * 2 : 0, .vbuf0 = 0x80000u + (uint64_t)b->me.base_vertex * 16,
                         .count = b->indexed ? (uint32_t)b->me.nindex : 6u, .itype = b->indexed ? DMV_IT_U16 : DMV_NONINDEXED,
                         .first = b->indexed ? b->me.base_vertex : b->me.base_vertex, .base_instance = 0, .ninst = (uint32_t)b->ninst,
                         .vb_elems = (uint32_t)(b->me.base_vertex + b->me.nvert)};
            dmv_assign(&ds, &in, &b->slot[f]);
        }
    }
    CHECK(o[0].slot[1].prev != DMV_NONE && o[1].slot[1].prev != DMV_NONE && o[2].slot[1].prev != DMV_NONE && o[3].slot[1].prev != DMV_NONE);
    CHECK(o[4].slot[1].prev == DMV_NONE && o[5].slot[1].prev != DMV_NONE);

    static float refv[W * H * 2]; static uint32_t ids[W * H]; static uint16_t mvh[W * H * 2], camh[W * H * 2];
    for (int f = 0; f < 2; f++) {
        for (int i = 0; i < no; i++) {   // uniforms of draw i, frame f
            scene_u *u = (scene_u *)((uint8_t *)ub.p + (size_t)ustride * (f * 16 + i));
            u->vp = vp[f]; u->pvp = vp[f ? 0 : 1 - 1 + 0];
            u->pvp = vp[0];
            for (int k = 0; k < 2; k++) { u->m[k] = o[i].m[f][k]; u->pm[k] = o[i].m[0][k]; }
            if (o[i].mode != 1) u->m[1] = u->m[0], u->pm[1] = u->pm[0];
            u->k[0] = (float)o[i].mode; u->k[1] = f ? t1 : t0; u->k[2] = t0; u->k[3] = (float)o[i].id;
            u->vpsz[0] = W; u->vpsz[1] = -H;
        }
        begin();
        layout(&depth, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo ca[2] = {{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = ref.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE},
                                           {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = idimg.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE}};
        VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth.view, .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue.depthStencil = {1, 0}};
        VkRenderingInfo rinfo = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}}, .layerCount = 1, .colorAttachmentCount = 2, .pColorAttachments = ca, .pDepthAttachment = &da};
        vkCmdBeginRendering(cb, &rinfo);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_p);
        VkViewport v = {jit[f][0], H + jit[f][1], W, -(float)H, 0, 1};   // flipped, as the port draws (and jittered in frame 1)
        VkRect2D sc = {{0, 0}, {W, H}};
        vkCmdSetViewport(cb, 0, 1, &v); vkCmdSetScissor(cb, 0, 1, &sc);
        VkBuffer vbs[2] = {vb.b, instb.b}; VkDeviceSize vofs[2] = {0, 0};
        vkCmdBindVertexBuffers(cb, 0, 2, vbs, vofs);
        vkCmdBindIndexBuffer(cb, ib.b, 0, VK_INDEX_TYPE_UINT16);
        for (int i = 0; i < no; i++) {
            obj *b = &o[i];
            if (!(f ? b->in_f1 : b->in_f0)) continue;
            uint32_t dyo = ustride * (uint32_t)(f * 16 + i);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, spl, 0, 1, &sset, 1, &dyo);
            store_push sp = {{0}, {0}};
            const dmv_out *s = &b->slot[f];
            if (s->off != DMV_NONE && (f == 0 || b->store_f1)) {
                uint64_t a = posb.a + (uint64_t)s->off * 16;
                sp.a[0] = (uint32_t)a; sp.a[1] = (uint32_t)(a >> 32); sp.a[2] = s->span; sp.a[3] = s->vlo;
                sp.b[0] = s->ilo; sp.b[1] = s->ninst; sp.b[2] = s->stamp;
            }
            vkCmdPushConstants(cb, spl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof sp, &sp);
            if (b->indexed) vkCmdDrawIndexed(cb, (uint32_t)b->me.nindex, (uint32_t)b->ninst, (uint32_t)b->me.first_index, b->me.base_vertex, 0);
            else vkCmdDraw(cb, 6, (uint32_t)b->ninst, (uint32_t)b->me.base_vertex, 0);
        }
        vkCmdEndRendering(cb);
        membar();
        layout(&depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
        if (f == 1) {   // the redraw of the paired draws
            VkRenderingAttachmentInfo ra[2] = {{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dmv.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                                .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE},
                                               {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dpd.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                                .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue.color.float32 = {-1, 0, 0, 0}}};
            VkRenderingAttachmentInfo rda = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth.view, .imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                                             .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_NONE};
            VkRenderingInfo r2 = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}}, .layerCount = 1, .colorAttachmentCount = 2, .pColorAttachments = ra, .pDepthAttachment = &rda};
            vkCmdBeginRendering(cb, &r2);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, redraw_p);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, rpl, 0, 1, &rset, 0, NULL);
            vkCmdSetViewport(cb, 0, 1, &v); vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdSetPrimitiveTopology(cb, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
            for (int i = 0; i < no; i++) {
                const dmv_out *s = &o[i].slot[1];
                if (s->off == DMV_NONE || s->prev == DMV_NONE) continue;
                uint64_t ca2 = posb.a + (uint64_t)s->off * 16, pa = posb.a + (uint64_t)s->prev * 16;
                redraw_push rp = {{(uint32_t)ca2, (uint32_t)(ca2 >> 32)}, {(uint32_t)pa, (uint32_t)(pa >> 32)}, {s->span, s->vlo, s->ilo, s->ninst}, {s->stamp, 0, 0, 0},
                                  {W, -(float)H, 4e-6f, 64}, {0, 1, 0, 0}};
                vkCmdPushConstants(cb, rpl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof rp, &rp);
                if (o[i].indexed) vkCmdDrawIndexed(cb, (uint32_t)o[i].me.nindex, (uint32_t)o[i].ninst, (uint32_t)o[i].me.first_index, o[i].me.base_vertex, 0);
                else vkCmdDraw(cb, 6, (uint32_t)o[i].ninst, (uint32_t)o[i].me.base_vertex, 0);
            }
            vkCmdEndRendering(cb);
            membar();
        }
        // dlss_mv.comp: the camera reprojection prev_vp * inverse(cur_vp); frame 1 also with the per-draw motion
        mv_push p; memset(&p, 0, sizeof p);
        float inv[16]; mat4 re;
        CHECK(inv4(vp[f].m, inv));
        mat4 ic; memcpy(ic.m, inv, sizeof inv);
        re = mul(vp[0], ic);
        memcpy(p.reproj, re.m, sizeof re.m);
        p.size[0] = W; p.size[1] = H; p.prev_valid = f; p.jitter[0] = jit[f][0]; p.jitter[1] = jit[f][1];
        p.flags = 0;
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, mv_p);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, mpl, 0, 1, &mset[f], 0, NULL);
        vkCmdPushConstants(cb, mpl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
        vkCmdDispatch(cb, (W + 7) / 8, (H + 7) / 8, 1);
        submit();
        if (f == 1) {
            readback(&mvout, VK_IMAGE_LAYOUT_GENERAL, camh, 4);   // the camera alone
            begin();
            p.flags = 16;
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, mv_p);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, mpl, 0, 1, &mset[f], 0, NULL);
            vkCmdPushConstants(cb, mpl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
            vkCmdDispatch(cb, (W + 7) / 8, (H + 7) / 8, 1);
            submit();
            readback(&mvout, VK_IMAGE_LAYOUT_GENERAL, mvh, 4);
            readback(&ref, VK_IMAGE_LAYOUT_GENERAL, refv, 8);
            readback(&idimg, VK_IMAGE_LAYOUT_GENERAL, ids, 4);
        }
    }
    // ---- the comparison, per object, on pixels whose four neighbours are the same object
    const char *names[7] = {"", "rigid moving cube", "skinned bar", "instanced grass", "static cube", "new draw (no pair)", "paired, not drawn this frame"};
    int npx[7] = {0}, good[7] = {0}, camgood[7] = {0}, camlike[7] = {0};
    double err[7] = {0}, cerr[7] = {0};
    for (int y = 1; y < H - 1; y++) for (int x = 1; x < W - 1; x++) {
        uint32_t id = ids[y * W + x];
        if (!id || id > 6 || ids[y * W + x - 1] != id || ids[y * W + x + 1] != id || ids[(y - 1) * W + x] != id || ids[(y + 1) * W + x] != id) continue;
        float mx = half2f(mvh[(y * W + x) * 2]), my = half2f(mvh[(y * W + x) * 2 + 1]);
        float cx = half2f(camh[(y * W + x) * 2]), cy = half2f(camh[(y * W + x) * 2 + 1]);
        float rx = refv[(y * W + x) * 2], ry = refv[(y * W + x) * 2 + 1];
        float e = hypotf(mx - rx, my - ry), ce = hypotf(cx - rx, cy - ry), cl = hypotf(mx - cx, my - cy);
        npx[id]++; err[id] += e; cerr[id] += ce;
        good[id] += e < 0.06f + 0.004f * hypotf(rx, ry);
        camgood[id] += ce < 0.06f + 0.004f * hypotf(rx, ry);
        camlike[id] += cl < 0.02f;
    }
    for (int id = 1; id <= 6; id++)
        printf("%-30s %5d px: per-draw within tolerance %5.1f%% (mean error %.3f px); camera only %5.1f%% (mean error %.3f px)\n", names[id], npx[id],
               npx[id] ? 100.0 * good[id] / npx[id] : 0, npx[id] ? err[id] / npx[id] : 0, npx[id] ? 100.0 * camgood[id] / npx[id] : 0, npx[id] ? cerr[id] / npx[id] : 0);
    for (int id = 1; id <= 6; id++) CHECK(npx[id] > 40);
    for (int id = 1; id <= 4; id++) CHECK(good[id] >= npx[id] * 98 / 100);
    for (int id = 1; id <= 3; id++) CHECK(camgood[id] < npx[id] / 2 && cerr[id] / (npx[id] ? npx[id] : 1) > 0.3);   // the camera alone is wrong on moving things
    CHECK(camgood[4] >= npx[4] * 98 / 100);   // and right on the static one
    for (int id = 5; id <= 6; id++) { CHECK(camlike[id] == npx[id]); CHECK(cerr[id] / (npx[id] ? npx[id] : 1) > 0.5); }   // camera motion stays

    // ---- the cost on this device: a 32k-triangle mesh (128 x 128 quads) covering most of the screen
    {
        mesh gm = grid(128, 3.2f);
        memcpy(vb.p, g_v, (size_t)g_nv * 16); memcpy(ib.p, g_i, (size_t)g_ni * 2);
        scene_u *u = (scene_u *)((uint8_t *)ub.p + (size_t)ustride * 40);
        memset(u, 0, sizeof *u);
        u->vp = u->pvp = vp[0]; u->m[0] = u->m[1] = u->pm[0] = u->pm[1] = ident(); u->k[3] = 7; u->vpsz[0] = W; u->vpsz[1] = -H;
        double t_plain = 1e9, t_store = 1e9, t_redraw = 1e9;
        VkViewport v = {0, H, W, -(float)H, 0, 1};
        VkRect2D sc = {{0, 0}, {W, H}};
        for (int rep = 0; rep < 5; rep++)
            for (int mode = 0; mode < 3; mode++) {
                begin();
                if (mode < 2) {
                    layout(&depth, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
                    VkRenderingAttachmentInfo ca[2] = {{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = ref.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE},
                                                       {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = idimg.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE}};
                    VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth.view, .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                                    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue.depthStencil = {1, 0}};
                    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}}, .layerCount = 1, .colorAttachmentCount = 2, .pColorAttachments = ca, .pDepthAttachment = &da};
                    vkCmdBeginRendering(cb, &ri);
                    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_p);
                    vkCmdSetViewport(cb, 0, 1, &v); vkCmdSetScissor(cb, 0, 1, &sc);
                    VkBuffer vbs[2] = {vb.b, instb.b}; VkDeviceSize vofs[2] = {0, 0};
                    vkCmdBindVertexBuffers(cb, 0, 2, vbs, vofs);
                    vkCmdBindIndexBuffer(cb, ib.b, 0, VK_INDEX_TYPE_UINT16);
                    uint32_t dyo = ustride * 40;
                    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, spl, 0, 1, &sset, 1, &dyo);
                    store_push sp = {{0}, {0}};
                    if (mode == 1) { uint64_t a = posb.a + (uint64_t)(rep & 1) * CAP * 16; sp.a[0] = (uint32_t)a; sp.a[1] = (uint32_t)(a >> 32); sp.a[2] = (uint32_t)gm.nvert; sp.a[3] = (uint32_t)gm.base_vertex; sp.b[1] = 1; sp.b[2] = 10 + (uint32_t)rep; }
                    vkCmdPushConstants(cb, spl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof sp, &sp);
                    vkCmdDrawIndexed(cb, (uint32_t)gm.nindex, 1, (uint32_t)gm.first_index, gm.base_vertex, 0);
                    vkCmdEndRendering(cb);
                    layout(&depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
                } else {
                    VkRenderingAttachmentInfo ra[2] = {{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dmv.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE},
                                                       {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dpd.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE}};
                    VkRenderingAttachmentInfo rda = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth.view, .imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_NONE};
                    VkRenderingInfo r2 = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {W, H}}, .layerCount = 1, .colorAttachmentCount = 2, .pColorAttachments = ra, .pDepthAttachment = &rda};
                    vkCmdBeginRendering(cb, &r2);
                    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, redraw_p);
                    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, rpl, 0, 1, &rset, 0, NULL);
                    vkCmdSetViewport(cb, 0, 1, &v); vkCmdSetScissor(cb, 0, 1, &sc);
                    vkCmdSetPrimitiveTopology(cb, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
                    vkCmdBindIndexBuffer(cb, ib.b, 0, VK_INDEX_TYPE_UINT16);
                    uint64_t ca2 = posb.a + (uint64_t)(rep & 1) * CAP * 16, pa = posb.a + (uint64_t)((rep & 1) ^ 1) * CAP * 16;
                    redraw_push rp = {{(uint32_t)ca2, (uint32_t)(ca2 >> 32)}, {(uint32_t)pa, (uint32_t)(pa >> 32)}, {(uint32_t)gm.nvert, (uint32_t)gm.base_vertex, 0, 1}, {10 + (uint32_t)rep, 0, 0, 0},
                                      {W, -(float)H, 4e-6f, 64}, {0, 1, 0, 0}};
                    vkCmdPushConstants(cb, rpl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof rp, &rp);
                    vkCmdDrawIndexed(cb, (uint32_t)gm.nindex, 1, (uint32_t)gm.first_index, gm.base_vertex, 0);
                    vkCmdEndRendering(cb);
                }
                struct timespec a, b2;
                clock_gettime(CLOCK_MONOTONIC, &a);
                submit();
                clock_gettime(CLOCK_MONOTONIC, &b2);
                double ms = (b2.tv_sec - a.tv_sec) * 1e3 + (b2.tv_nsec - a.tv_nsec) / 1e6;
                double *t = mode == 0 ? &t_plain : mode == 1 ? &t_store : &t_redraw;
                if (ms < *t) *t = ms;
            }
        printf("cost on this device (%s), %d triangles, %d vertices at %dx%d: drawn %.3f ms, drawn with the store %.3f ms (+%.0f%%), redrawn %.3f ms (%.0f%% of the draw)\n",
               props.deviceName, gm.nindex / 3, gm.nvert, W, H, t_plain, t_store, 100.0 * (t_store - t_plain) / t_plain, t_redraw, 100.0 * t_redraw / t_plain);
    }
    if (fails) { printf("test_dmv_gpu: %d failure(s)\n", fails); return 1; }
    printf("test_dmv_gpu: all passed\n");
    return 0;
}
