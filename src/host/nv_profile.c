// [UIT 0567] (nv_profile.h) before anything loads the Vulkan driver (boot.c)
#include <stdio.h>
#include "nv_profile.h"
#ifdef _WIN32
#include <windows.h>
static int run(int mode, int *value) {
    HMODULE m = LoadLibraryExA("nvapi64.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    *value = -1;
    if (!m) return NVPR_NONE;
    nvp_query q = (nvp_query)(void *)GetProcAddress(m, "nvapi_QueryInterface");
    static wchar_t exe[2048];
    DWORD n = GetModuleFileNameW(NULL, exe, 2048);
    if (!q || !n || n >= 2047) return NVPR_NONE;
    const char *step; int err;
    int r = nvp_present(q, (const uint16_t *)exe, (const uint16_t *)L"Ultra Instinct Tears", mode, value, &step, &err);
    if (r == NVPR_FAILED) fprintf(stderr, "[totk-vk] [UIT 0567] NVIDIA driver settings: %s failed (%d): nothing changed\n", step, err);
    return r;
}
int nv_present_value(void) { int v; return run(-1, &v) == NVPR_SAME ? v : -2; }   // NVP_..., -1 not set for this program, -2 not known
void nv_present_apply(void) {
    const char *e = getenv("TOTK_NV_PRESENT");
    if (!e || (*e != '0' && *e != '1') || e[1]) return;   // unset: the driver's settings are not even opened
    int v, r = run(*e == '1', &v);
    fprintf(stderr, "[totk-vk] [UIT 0567] NVIDIA present method: %s (TOTK_NV_PRESENT=%s)\n",
            r == NVPR_NONE ? "no NVIDIA driver, nothing to do" : r == NVPR_FAILED ? "not changed" :
            r == NVPR_SET ? "set to layered on DXGI Swapchain for this program" : r == NVPR_CLEARED ? "this program's value removed, the driver chooses" :
            *e == '1' ? "layered on DXGI Swapchain already" : "the driver chooses already", e);
}
#else
int nv_present_value(void) { return -2; }
void nv_present_apply(void) {}
#endif
