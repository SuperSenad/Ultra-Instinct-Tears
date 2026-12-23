// [UIT 0567] TOTK_NV_PRESENT (Graphics > More display settings > Skip the Windows desktop (NVIDIA)): the driver's "Vulkan/OpenGL present
// method" for this program. "1" is "Prefer layered on DXGI Swapchain", "0" puts the driver's own choice back, unset
// leaves the driver's settings alone and never opens them.
//
// Why: with the driver's native method a full screen window is drawn onto the Windows desktop by the compositor (dwm.exe),
// which took 23% of an RTX 3080 Ti's 3D engine at 4K; layered on DXGI the picture goes to the display directly (under 1%),
// and TotK's heaviest view went from 112 to 121 FPS.
//
// How: the driver's settings database (NVAPI DRS), the same place NVIDIA Control Panel writes: one value, in the profile
// of this .exe only. A profile that is there already is used, never replaced; every other value in it stays. It is
// written before the Vulkan driver is loaded, so it holds for this run. Nothing needs administrator rights; without an
// NVIDIA driver nothing happens. The structures are NVIDIA's (MIT, third_party/licenses/NVIDIA-nvapi.txt).
// The logic takes the function lookup as a parameter: tools/tests/test_nv_profile.c.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint16_t nvp_str[2048];
#define NVP_VER(t, v) (uint32_t)(sizeof(t) | (v) << 16)
#pragma pack(push, 4)
typedef struct {
    uint32_t version; nvp_str name; uint32_t id, type, location, is_predefined, predefined_valid;
    union { uint32_t u32; uint8_t raw[4 + 4096]; } predefined;
    union { uint32_t u32; uint8_t raw[4 + 4096]; } current;
} nvp_setting;
#pragma pack(pop)
typedef struct { uint32_t version, is_predefined; nvp_str app, friendly, launcher, in_folder; uint32_t flags; nvp_str command_line; } nvp_app;
typedef struct { uint32_t version; nvp_str name; uint32_t gpu, is_predefined, napps, nsettings; } nvp_profile;
_Static_assert(sizeof(nvp_setting) == 12320 && sizeof(nvp_app) == 20492 && sizeof(nvp_profile) == 4116, "NVAPI structures");

enum { NVP_PRESENT_ID = 0x20D690F8, NVP_NATIVE = 0, NVP_LAYERED = 1, NVP_AUTO = 2 };
enum { NVP_NO_SETTING = -160, NVP_NO_PROFILE = -163, NVP_NO_APP = -166 };
enum { NVPR_NONE, NVPR_SAME, NVPR_SET, NVPR_CLEARED, NVPR_FAILED };   // no NVIDIA driver / as wanted already / written / put back / see *err
typedef void *(*nvp_query)(uint32_t id);

// mode: 1 layered, 0 the driver's own choice, -1 only read. exe: this program's full path. *value: what the program has
// now (NVP_..., -1 not known). *step, *err: where it failed and NVAPI's status.
static inline int nvp_present(nvp_query q, const uint16_t *exe, const uint16_t *title, int mode, int *value, const char **step, int *err) {
    typedef int (*f0)(void); typedef int (*fs)(void **); typedef int (*fh)(void *); typedef int (*fa)(void *, const uint16_t *, void **, nvp_app *);
    typedef int (*fp)(void *, const uint16_t *, void **); typedef int (*fc)(void *, nvp_profile *, void **); typedef int (*fca)(void *, void *, nvp_app *);
    typedef int (*fg)(void *, void *, uint32_t, nvp_setting *); typedef int (*fw)(void *, void *, nvp_setting *); typedef int (*fd)(void *, void *, uint32_t);
    f0 init = (f0)q(0x0150e828); fs create = (fs)q(0x0694d52e); fh destroy = (fh)q(0xdad9cff8), load = (fh)q(0x375dbd6b), save = (fh)q(0xfcbc7e14);
    fa find_app = (fa)q(0xeee566b2); fp find_profile = (fp)q(0x7e4a9a0b); fc new_profile = (fc)q(0xcc176068); fca new_app = (fca)q(0x4347a9de);
    fg get = (fg)q(0x73bf8338); fw set = (fw)q(0x577dd202); fd del = (fd)q(0xe4a26362);
    *value = -1; *step = ""; *err = 0;
    if (!init || !create || !destroy || !load || !save || !find_app || !find_profile || !new_profile || !new_app || !get || !set || !del) return NVPR_NONE;
    if (init()) return NVPR_NONE;
    void *s = NULL, *p = NULL;
    int r, res = NVPR_FAILED;
    nvp_app *app = (nvp_app *)calloc(1, sizeof *app); nvp_setting *v = (nvp_setting *)calloc(1, sizeof *v); nvp_profile *np = (nvp_profile *)calloc(1, sizeof *np);
#define NVP_TRY(what, call) do { *step = what; if ((r = (call))) { *err = r; goto out; } } while (0)
    if (!app || !v || !np) { *step = "memory"; goto out; }
    NVP_TRY("CreateSession", create(&s));
    NVP_TRY("LoadSettings", load(s));
    app->version = NVP_VER(nvp_app, 4);
    *step = "FindApplicationByName";
    r = find_app(s, exe, &p, app);
    if (r && r != NVP_NO_APP) { *err = r; goto out; }
    int listed = !r, own = 0;
    if (listed) {
        v->version = NVP_VER(nvp_setting, 1);
        *step = "GetSetting";
        r = get(s, p, NVP_PRESENT_ID, v);
        if (r && r != NVP_NO_SETTING) { *err = r; goto out; }
        if (!r) { *value = (int)v->current.u32; own = v->location == 0 && !v->is_predefined; }
    }
    if (mode < 0) { res = NVPR_SAME; goto out; }
    if (mode == 0) {   // the program's own value goes; what is left is the driver's (or the player's global) choice
        if (!own) { res = NVPR_SAME; goto out; }
        NVP_TRY("DeleteProfileSetting", del(s, p, NVP_PRESENT_ID));
        NVP_TRY("SaveSettings", save(s));
        *value = -1; res = NVPR_CLEARED;
        goto out;
    }
    if (listed && *value == NVP_LAYERED) { res = NVPR_SAME; goto out; }
    if (!listed) {
        *step = "FindProfileByName";
        r = find_profile(s, title, &p);
        if (r && r != NVP_NO_PROFILE) { *err = r; goto out; }
        if (r) {
            np->version = NVP_VER(nvp_profile, 1);
            for (int i = 0; i < 2047 && title[i]; i++) np->name[i] = title[i];
            NVP_TRY("CreateProfile", new_profile(s, np, &p));
        }
        memset(app, 0, sizeof *app);
        app->version = NVP_VER(nvp_app, 4);
        for (int i = 0; i < 2047 && exe[i]; i++) app->app[i] = exe[i];
        for (int i = 0; i < 2047 && title[i]; i++) app->friendly[i] = title[i];
        NVP_TRY("CreateApplication", new_app(s, p, app));
    }
    memset(v, 0, sizeof *v);
    v->version = NVP_VER(nvp_setting, 1); v->id = NVP_PRESENT_ID; v->current.u32 = NVP_LAYERED;   // type 0: a DWORD
    NVP_TRY("SetSetting", set(s, p, v));
    NVP_TRY("SaveSettings", save(s));
    *value = NVP_LAYERED; res = NVPR_SET;
out:
#undef NVP_TRY
    if (s) destroy(s);
    free(app); free(v); free(np);
    return res;
}
