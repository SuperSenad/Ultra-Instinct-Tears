// [UIT 0490] Low latency: NVIDIA Reflex (VK_NV_low_latency2) or AMD Anti-Lag 2 (VK_AMD_anti_lag); see latency.h.
// The game's frame N ends at its nvnQueuePresentTexture: the markers for N (simulation and render submission end) are
// set there, then the driver's sleep runs and frame N + 1's simulation starts when it returns. The window's present
// (present.c, another thread) carries the id of the newest game frame it shows, so the driver can match the two.
#include "latency.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/logline.h"
#define LOG(...) uit_logline("[totk-latency] " __VA_ARGS__)

int vk_latency_wanted(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("TOTK_REFLEX");
        v = !e || !*e || !strcmp(e, "-") || !strcmp(e, "off") || !strcmp(e, "0") ? 0 : !strcmp(e, "auto") ? 1 : !strcmp(e, "boost") ? 3 : 2;
    }
    return v;
}

static PFN_vkSetLatencySleepModeNV p_mode;
static PFN_vkLatencySleepNV p_sleep;
static PFN_vkSetLatencyMarkerNV p_marker;
static PFN_vkAntiLagUpdateAMD p_antilag;
static VkSemaphore g_sem;               // Reflex: the driver signals it when the next frame may start
static uint64_t g_sem_value;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;   // the swapchain between the game's and the present thread
static VkSwapchainKHR g_sc;
static _Atomic uint64_t g_frame;        // the newest game frame that ended (its id; ids start at 1)
static uint64_t g_last_present;         // present thread: the last id it presented with (ids must increase)
static unsigned g_timeouts;

void vk_latency_device(void) {
    int want = vk_latency_wanted();
    if (!want) { vkc.latency = 0; return; }
    if (vkc.latency == 1) {
        p_mode = (PFN_vkSetLatencySleepModeNV)vk.vkGetDeviceProcAddr(vkc.device, "vkSetLatencySleepModeNV");
        p_sleep = (PFN_vkLatencySleepNV)vk.vkGetDeviceProcAddr(vkc.device, "vkLatencySleepNV");
        p_marker = (PFN_vkSetLatencyMarkerNV)vk.vkGetDeviceProcAddr(vkc.device, "vkSetLatencyMarkerNV");
        VkSemaphoreTypeCreateInfo ti = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
        VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti};
        if (!p_mode || !p_sleep || !p_marker || vk.vkCreateSemaphore(vkc.device, &si, NULL, &g_sem) != VK_SUCCESS) {
            LOG("NVIDIA Reflex: the driver's functions are missing; off");
            vkc.latency = 0;
        }
    } else if (vkc.latency == 2) {
        p_antilag = (PFN_vkAntiLagUpdateAMD)vk.vkGetDeviceProcAddr(vkc.device, "vkAntiLagUpdateAMD");
        if (!p_antilag) { LOG("AMD Anti-Lag 2: the driver's function is missing; off"); vkc.latency = 0; }
    }
    LOG("low latency: %s (TOTK_REFLEX=%s)", vkc.latency == 1 ? (want == 3 ? "NVIDIA Reflex + boost" : "NVIDIA Reflex") :
        vkc.latency == 2 ? "AMD Anti-Lag 2" : "not available on this GPU / driver", getenv("TOTK_REFLEX"));
}

const void *vk_latency_swapchain_next(const void *next) {
    static VkSwapchainLatencyCreateInfoNV li = {VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV, .latencyModeEnable = VK_TRUE};
    if (vkc.latency != 1) return next;
    li.pNext = next;
    return &li;
}

void vk_latency_swapchain(VkSwapchainKHR sc) {
    if (vkc.latency != 1) return;
    pthread_mutex_lock(&g_mu);
    g_sc = sc;
    g_last_present = 0;
    if (sc) {
        VkLatencySleepModeInfoNV m = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV, .lowLatencyMode = VK_TRUE,
                                      .lowLatencyBoost = vk_latency_wanted() == 3, .minimumIntervalUs = 0};
        VkResult r = p_mode(vkc.device, sc, &m);
        if (r != VK_SUCCESS) LOG("NVIDIA Reflex: the sleep mode was refused (%d)", (int)r);
    }
    pthread_mutex_unlock(&g_mu);
}

static void marker(VkSwapchainKHR sc, uint64_t id, VkLatencyMarkerNV m) {
    VkSetLatencyMarkerInfoNV mi = {VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV, .presentID = id, .marker = m};
    p_marker(vkc.device, sc, &mi);
}

uint64_t vk_latency_present_begin(void) {
    uint64_t id = atomic_load(&g_frame);
    if (vkc.latency == 2) {
        VkAntiLagPresentationInfoAMD pi = {VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD, .stage = VK_ANTI_LAG_STAGE_PRESENT_AMD, .frameIndex = id};
        VkAntiLagDataAMD d = {VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD, .mode = VK_ANTI_LAG_MODE_ON_AMD, .pPresentationInfo = &pi};
        if (id) p_antilag(vkc.device, &d);
        return 0;
    }
    if (vkc.latency != 1 || !id || id <= g_last_present) return 0;   // a repaint of a frame already shown: no id
    pthread_mutex_lock(&g_mu);
    if (g_sc) marker(g_sc, id, VK_LATENCY_MARKER_PRESENT_START_NV);
    pthread_mutex_unlock(&g_mu);
    g_last_present = id;
    return id;
}
void vk_latency_present_end(uint64_t id) {
    if (vkc.latency != 1 || !id) return;
    pthread_mutex_lock(&g_mu);
    if (g_sc) marker(g_sc, id, VK_LATENCY_MARKER_PRESENT_END_NV);
    pthread_mutex_unlock(&g_mu);
}

void uit_latency_frame_end(uint64_t frame) {
    if (!vkc.latency || !frame) return;
    uint64_t next = frame + 1;
    if (vkc.latency == 2) {   // Anti-Lag 2: its wait is inside the call, at the input stage of the next frame
        VkAntiLagPresentationInfoAMD pi = {VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD, .stage = VK_ANTI_LAG_STAGE_INPUT_AMD, .frameIndex = next};
        VkAntiLagDataAMD d = {VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD, .mode = VK_ANTI_LAG_MODE_ON_AMD, .pPresentationInfo = &pi};
        atomic_store(&g_frame, frame);
        p_antilag(vkc.device, &d);
        return;
    }
    pthread_mutex_lock(&g_mu);
    VkSwapchainKHR sc = g_sc;
    uint64_t value = 0;
    if (sc) {
        marker(sc, frame, VK_LATENCY_MARKER_SIMULATION_END_NV);
        marker(sc, frame, VK_LATENCY_MARKER_RENDERSUBMIT_START_NV);
        marker(sc, frame, VK_LATENCY_MARKER_RENDERSUBMIT_END_NV);
        atomic_store(&g_frame, frame);
        value = ++g_sem_value;
        VkLatencySleepInfoNV si = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV, .signalSemaphore = g_sem, .value = value};
        if (p_sleep(vkc.device, sc, &si) != VK_SUCCESS) value = 0;
    }
    pthread_mutex_unlock(&g_mu);
    if (value) {
        VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &g_sem, .pValues = &value};
        if (vk.vkWaitSemaphores(vkc.device, &wi, 50000000ull) == VK_TIMEOUT && g_timeouts++ < 3)
            LOG("NVIDIA Reflex: the sleep was not signalled in 50 ms; the frame went ahead");
    }
    pthread_mutex_lock(&g_mu);
    if (g_sc) { marker(g_sc, next, VK_LATENCY_MARKER_SIMULATION_START_NV); marker(g_sc, next, VK_LATENCY_MARKER_INPUT_SAMPLE_NV); }
    pthread_mutex_unlock(&g_mu);
}
