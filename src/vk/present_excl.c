// [UIT 0563] TOTK_FULLSCREEN_EXCLUSIVE (Graphics > Display > Exclusive fullscreen, off by default): the game's picture goes
// to the display by itself while it is full screen and in front, instead of through the Windows desktop.
//
// Why: fullscreen here is a borderless window. Windows may then draw every frame of it onto the desktop with whatever else
// is shown (overlays, widgets, another monitor), on the same graphics card: measured at 23% of the card's 3D engine at 4K,
// with a slow frame 30 times a second. VK_EXT_full_screen_exclusive lets the program take the display.
//  allow: the driver may do it when it sees fit. 1: the game asks for it, and asks again when it comes back to the front.
// The display is given back when the window loses the focus (Windows takes it; the next picture then goes the usual way).
// The types are written out here: vulkan_win32.h is not in every header set this is built with.
#include "vk.h"
#include "present_excl.h"
#include "../runtime/logline.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#define LOG(...) uit_logline("[totk-vk] " __VA_ARGS__)

typedef struct { int sType; const void *pNext; int mode; } excl_info;           // VkSurfaceFullScreenExclusiveInfoEXT
typedef struct { int sType; const void *pNext; void *monitor; } excl_monitor;   // VkSurfaceFullScreenExclusiveWin32InfoEXT
typedef VkResult(VKAPI_PTR *excl_fn)(VkDevice, VkSwapchainKHR);
enum { EXCL_ALLOWED = 1, EXCL_APP = 3, EXCL_LOST = -1000255000 };

int vkp_excl_mode(void) {   // 0 off, 1 the driver may, 2 asked for
    static _Atomic int v = -1;
    int m = atomic_load_explicit(&v, memory_order_relaxed);
    if (m >= 0) return m;
    const char *e = getenv("TOTK_FULLSCREEN_EXCLUSIVE");
    m = !e ? 0 : !strcmp(e, "allow") ? 1 : !strcmp(e, "1") || !strcmp(e, "on") ? 2 : 0;
    atomic_store(&v, m);
    return m;
}

#ifdef _WIN32
#include <windows.h>
static int g_app, g_held, g_said;   // the present thread's: this swapchain may be asked for / the display is ours
static uint64_t g_try_at;
static HWND hwnd_of(SDL_Window *w) { return (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL); }
static int full(SDL_Window *w) { return (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN) != 0; }

const void *vkp_excl_next(const void *next, SDL_Window *w) {   // for the swapchain made now
    static excl_info info; static excl_monitor mon;
    g_app = g_held = 0;
    int m = vkp_excl_mode();
    if (!m || !vkc.has_fse || !w || !full(w)) return next;
    info = (excl_info){1000255000, next, m == 2 ? EXCL_APP : EXCL_ALLOWED};
    if (m == 1) return &info;
    HWND h = hwnd_of(w);
    HMONITOR mo = h ? MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) : NULL;
    if (!mo) { info.mode = EXCL_ALLOWED; return &info; }
    mon = (excl_monitor){1000255001, next, mo};
    info.pNext = &mon;
    g_app = 1;
    g_try_at = 0;
    return &info;
}
void vkp_excl_poll(VkSwapchainKHR sc, SDL_Window *w) {   // before each picture: take the display when in front
    if (!g_app || g_held || !w || !full(w) || GetForegroundWindow() != hwnd_of(w)) return;
    uint64_t now = SDL_GetTicks();
    if (now < g_try_at) return;
    g_try_at = now + 1000;
    static excl_fn take;
    if (!take) take = (excl_fn)vk.vkGetDeviceProcAddr(vkc.device, "vkAcquireFullScreenExclusiveModeEXT");
    VkResult r = take ? take(vkc.device, sc) : VK_ERROR_EXTENSION_NOT_PRESENT;
    g_held = r == VK_SUCCESS;
    if (g_said < 12) { g_said++; LOG("[UIT 0563] exclusive fullscreen: %s (%d)", g_held ? "the display is the game's" : "not given by the driver, shown through the desktop", (int)r); }
}
int vkp_excl_lost(VkResult r) {   // the display was taken away: a new swapchain, shown through the desktop until it is back
    if ((int)r != EXCL_LOST) return 0;
    g_held = 0;
    if (g_said < 12) { g_said++; LOG("[UIT 0563] exclusive fullscreen: Windows took the display back"); }
    return 1;
}
#else
const void *vkp_excl_next(const void *next, SDL_Window *w) { (void)w; return next; }
void vkp_excl_poll(VkSwapchainKHR sc, SDL_Window *w) { (void)sc; (void)w; }
int vkp_excl_lost(VkResult r) { (void)r; return 0; }
#endif
