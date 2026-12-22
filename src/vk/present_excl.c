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
// The present thread's. A swapchain is only made to be asked for (EXCL_APP) while the window is in front and asking has not
// just failed: after a failed ask the driver reports the mode lost for every picture, and making the same swapchain again
// would go on for ever with nothing shown. So a refusal means an ordinary swapchain, and one more try each time the window
// comes back to the front, EXCL_TRIES in all.
enum { EXCL_TRIES = 3 };
static int g_app, g_held;     // this swapchain may be asked for / the display is ours
static int g_fails, g_wait;   // refusals so far / wait for the window to leave the front and come back
static int g_away, g_said;
static HWND hwnd_of(SDL_Window *w) { return (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL); }
static int full(SDL_Window *w) { return (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN) != 0; }
static void say(const char *what, int r) {
    if (g_said >= 16) return;
    g_said++;
    LOG("[UIT 0563] exclusive fullscreen: %s (%d)", what, r);
}

const void *vkp_excl_next(const void *next, SDL_Window *w) {   // for the swapchain made now
    static excl_info info; static excl_monitor mon;
    g_app = g_held = 0;
    int m = vkp_excl_mode();
    if (!m || !vkc.has_fse || !w || !full(w)) return next;
    info = (excl_info){1000255000, next, EXCL_ALLOWED};
    HWND h = hwnd_of(w);
    if (m == 1 || g_wait || g_fails >= EXCL_TRIES || !h || GetForegroundWindow() != h) return &info;
    mon = (excl_monitor){1000255001, next, MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST)};
    info.pNext = &mon;
    info.mode = EXCL_APP;
    g_app = 1;
    return &info;
}
int vkp_excl_poll(VkSwapchainKHR sc, SDL_Window *w) {   // before each picture; 1: a new swapchain is wanted
    if (vkp_excl_mode() != 2 || !vkc.has_fse || !w) return 0;
    if (GetForegroundWindow() != hwnd_of(w)) { g_away = 1; return 0; }
    if (g_away) { g_away = 0; g_wait = 0; }
    if (!full(w) || g_held) return 0;
    if (!g_app) return !g_wait && g_fails < EXCL_TRIES;   // in front (again): one that can be asked for
    static excl_fn take;
    if (!take) take = (excl_fn)vk.vkGetDeviceProcAddr(vkc.device, "vkAcquireFullScreenExclusiveModeEXT");
    VkResult r = take ? take(vkc.device, sc) : VK_ERROR_EXTENSION_NOT_PRESENT;
    g_held = r == VK_SUCCESS;
    if (g_held) { say("the display is the game's", 0); return 0; }
    say("not given by the driver; shown the usual way", (int)r);
    g_app = 0; g_wait = 1; g_fails++;
    return 1;
}
int vkp_excl_lost(VkResult r) {   // the display was taken away: a new swapchain
    if ((int)r != EXCL_LOST) return 0;
    if (g_app && !g_held) { g_wait = 1; g_fails++; }
    say("Windows took the display back", (int)r);
    g_held = g_app = 0;
    return 1;
}
#else
const void *vkp_excl_next(const void *next, SDL_Window *w) { (void)w; return next; }
int vkp_excl_poll(VkSwapchainKHR sc, SDL_Window *w) { (void)sc; (void)w; return 0; }
int vkp_excl_lost(VkResult r) { (void)r; return 0; }
#endif
