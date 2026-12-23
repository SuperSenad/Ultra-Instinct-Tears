// [UIT 0490] Low latency: NVIDIA Reflex (VK_NV_low_latency2) or AMD Anti-Lag 2 (VK_AMD_anti_lag); see latency.h.
// The game's frame N ends at its nvnQueuePresentTexture: the markers for N (simulation and render submission end) are
// set there, then the driver's sleep runs and frame N + 1's simulation starts when it returns. The window's present
// (present.c, another thread) carries the id of the game frame it shows, so the driver can match the two ([UIT 0545]
// that frame's own number, which travels with the picture; before, the newest one the game had finished).
#include "latency.h"
#include "latency_rules.h"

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
static _Atomic int g_stopped;           // [UIT 0545] the driver's signals kept coming late: off for the session
static lat_submits g_submits;           // [UIT 0547] under g_mu
static _Atomic uint64_t g_submitted;    // [UIT 0547] the newest frame whose submits have all been made
static lat_guard g_guard;               // [UIT 0545] the game's thread only

uint64_t runtime_now_ns(void);
static int guard_on(void) {   // TOTK_REFLEX_GUARD=0: as before 0545 (the newest frame's id, waits of up to 50 ms, never stops)
    static _Atomic int v = -1;
    int x = atomic_load_explicit(&v, memory_order_relaxed);
    if (x < 0) {
        const char *e = getenv("TOTK_REFLEX_GUARD");
        x = !(e && *e == '0');
        atomic_store_explicit(&v, x, memory_order_relaxed);
        if (!x) LOG("[UIT 0545] TOTK_REFLEX_GUARD=0: presents carry the newest frame's id and a late signal is waited for up to 50 ms, as before");
    }
    return x;
}

static int submits_on(void) {   // [UIT 0547] TOTK_REFLEX_SUBMITS=0: markers at the game's present and submits without an id, as before
    static _Atomic int v = -1;
    int x = atomic_load_explicit(&v, memory_order_relaxed);
    if (x < 0) {
        const char *e = getenv("TOTK_REFLEX_SUBMITS");
        x = !(e && *e == '0');
        atomic_store_explicit(&v, x, memory_order_relaxed);
        LOG("[UIT 0547] %s (TOTK_REFLEX_SUBMITS)", x ? "each GPU submission carries its game frame's id, with the markers around the real submissions"
                                                      : "submissions without an id, markers at the game's present, as before");
    }
    return x;
}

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
        VkLatencySleepModeInfoNV m = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV, .lowLatencyMode = !atomic_load(&g_stopped),
                                      .lowLatencyBoost = vk_latency_wanted() == 3 && !atomic_load(&g_stopped), .minimumIntervalUs = 0};
        VkResult r = p_mode(vkc.device, sc, &m);
        if (r != VK_SUCCESS) LOG("NVIDIA Reflex: the sleep mode was refused (%d)", (int)r);
    }
    pthread_mutex_unlock(&g_mu);
}

static void marker(VkSwapchainKHR sc, uint64_t id, VkLatencyMarkerNV m) {
    VkSetLatencyMarkerInfoNV mi = {VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV, .presentID = id, .marker = m};
    p_marker(vkc.device, sc, &mi);
}

// [UIT 0547] (latency_rules.h, 4)
const void *vk_latency_tag(uint64_t frame, VkLatencySubmissionPresentIdNV *t, const void *next) {
    if (vkc.latency != 1 || !frame || atomic_load(&g_stopped) || !submits_on()) return next;
    uint64_t prev = 0;
    pthread_mutex_lock(&g_mu);
    int r = g_sc ? lat_submit(&g_submits, frame, &prev) : 0;
    if (r & LAT_END_BEFORE) marker(g_sc, prev, VK_LATENCY_MARKER_RENDERSUBMIT_END_NV);
    if (r & LAT_START) {   // the game's commands for the frame are arriving: its simulation part is over
        marker(g_sc, frame, VK_LATENCY_MARKER_SIMULATION_END_NV);
        marker(g_sc, frame, VK_LATENCY_MARKER_RENDERSUBMIT_START_NV);
    }
    pthread_mutex_unlock(&g_mu);
    if (!(r & LAT_TAG)) return next;
    *t = (VkLatencySubmissionPresentIdNV){VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV, next, frame};
    return t;
}
void vk_latency_submitted(uint64_t frame) {
    if (vkc.latency != 1 || !frame || atomic_load(&g_stopped) || !submits_on()) return;
    pthread_mutex_lock(&g_mu);
    if (g_sc && lat_submit_last(&g_submits, frame)) {
        marker(g_sc, frame, VK_LATENCY_MARKER_RENDERSUBMIT_END_NV);
        atomic_store(&g_submitted, frame);
    }
    pthread_mutex_unlock(&g_mu);
}

uint64_t vk_latency_present_begin(uint64_t shown) {
    if (!vkc.latency) return 0;
    uint64_t id = atomic_load(&g_frame);
    // [UIT 0547] ready to be shown once its submits are marked: the game's own mark for the frame may come a moment later
    if (vkc.latency == 1 && submits_on()) id = atomic_load(&g_submitted);
    if (vkc.latency == 1 && guard_on()) {
        if (atomic_load(&g_stopped)) return 0;
        id = lat_present_id(shown, id, g_last_present);
    }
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
const void *vk_latency_present_tag(uint64_t id, VkLatencySubmissionPresentIdNV *t, const void *next) {   // [UIT 0547]
    if (vkc.latency != 1 || !id || !submits_on()) return next;
    *t = (VkLatencySubmissionPresentIdNV){VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV, next, id};
    return t;
}
void vk_latency_present_end(uint64_t id) {
    if (vkc.latency != 1 || !id) return;
    pthread_mutex_lock(&g_mu);
    if (g_sc) marker(g_sc, id, VK_LATENCY_MARKER_PRESENT_END_NV);
    pthread_mutex_unlock(&g_mu);
}

// [UIT 0545] the driver's signals keep coming late: Reflex off until the game is started again
static void stop_reflex(void) {
    pthread_mutex_lock(&g_mu);
    atomic_store(&g_stopped, 1);
    if (g_sc) {
        VkLatencySleepModeInfoNV m = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV, .lowLatencyMode = VK_FALSE};
        p_mode(vkc.device, g_sc, &m);
    }
    pthread_mutex_unlock(&g_mu);
    LOG("[UIT 0545] NVIDIA Reflex: its signal to start the next frame keeps coming late (%u times so far): off until the game is "
        "started again, so it cannot cause stutter", g_timeouts);
}

void uit_latency_frame_end(uint64_t frame) {
    if (!vkc.latency || !frame || atomic_load(&g_stopped)) return;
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
        if (!submits_on()) {   // [UIT 0547] else set around the frame's real submits (vk_latency_tag)
            marker(sc, frame, VK_LATENCY_MARKER_SIMULATION_END_NV);
            marker(sc, frame, VK_LATENCY_MARKER_RENDERSUBMIT_START_NV);
            marker(sc, frame, VK_LATENCY_MARKER_RENDERSUBMIT_END_NV);
        }
        atomic_store(&g_frame, frame);
        uint64_t seen = 0;   // [UIT 0545] the last signal is still to come: no second request on top of it
        int owed = guard_on() && g_sem_value && vk.vkGetSemaphoreCounterValue(vkc.device, g_sem, &seen) == VK_SUCCESS && seen < g_sem_value;
        if (!owed) value = g_sem_value + 1;
        VkLatencySleepInfoNV si = {VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV, .signalSemaphore = g_sem, .value = value};
        if (value) {
            if (p_sleep(vkc.device, sc, &si) != VK_SUCCESS) value = 0;
            else g_sem_value = value;
        }
    }
    pthread_mutex_unlock(&g_mu);
    if (value) {
        VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &g_sem, .pValues = &value};
        uint64_t limit = guard_on() ? lat_guard_limit(&g_guard) : 50000000ull;
        if (vk.vkWaitSemaphores(vkc.device, &wi, limit) == VK_TIMEOUT) {
            if (g_timeouts++ < 3) LOG("NVIDIA Reflex: the sleep was not signalled in %.1f ms; the frame went ahead", (double)limit / 1e6);
            if (guard_on() && lat_guard_late(&g_guard)) { stop_reflex(); return; }
        }
    }
    if (guard_on()) lat_guard_frame(&g_guard, runtime_now_ns());
    pthread_mutex_lock(&g_mu);
    if (g_sc) { marker(g_sc, next, VK_LATENCY_MARKER_SIMULATION_START_NV); marker(g_sc, next, VK_LATENCY_MARKER_INPUT_SAMPLE_NV); }
    pthread_mutex_unlock(&g_mu);
}
