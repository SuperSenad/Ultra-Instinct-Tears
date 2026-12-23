/* Starts the recompiled game the way MacNativeGames' loader.c boot() does: the main guest thread enters the SDK's own
 * nn::init::Start(main thread handle, 0, loader callback, module initializers, module finalizers).
 *   totk <exefs dir>
 */
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "uit_playtime.h"
#include "version.h"   // build/version.h (tools/build_game.py, tools/version.py)
#ifdef _WIN32
#include <windows.h>
#endif

static void loader_ready(Cpu *c) { (void)c; fprintf(stderr, "[totk] rtld callback: modules linked\n"); }

static void module_inits(Cpu *c) {
    (void)c;
    fprintf(stderr, "[totk] SDK startup returned; running module constructors\n");
    for (int i = 0; i < g_nmodules; i++) {
        Module *m = &g_modules[i];
        if (!m->init) continue;
        fprintf(stderr, "[totk] ENTER %s DT_INIT\n", m->name);
        GCALL0(m->init);
        fprintf(stderr, "[totk] RETURN %s DT_INIT\n", m->name);
    }
}

static void module_finis(Cpu *c) { (void)c; runtime_fail("guest exited: module finalizers not yet implemented"); }

// The guest window is claimed before anything else in the process can allocate there (the C runtime, thread stacks).
// The executable is also linked without high-entropy ASLR, which otherwise scatters the process's own allocations
// over the whole 47-bit space, the window included.
static bool g_window;
__attribute__((constructor(101))) static void claim_guest_window(void) { g_window = plat_reserve_guest(GUEST_LO, GUEST_HI); }

static void *game_main(void *unused);

// The game's folder (tools/setup.py makes it: data\\, userdata\\, ultrainstincttears.cfg, UltraInstinctTears.exe) becomes
// the working directory: the exe's folder, or its parent for build\\UltraInstinctTears.exe. Every path below is relative
// to it; the defaults are setup.py's layout (data\\exefs, data\\romfs, data\\shaders\\ryujinx, data\\textures, data\\fonts,
// userdata). ultrainstincttears.cfg there may name other places: lines "name=value" give the ExeFS (exefs=), the RomFS
// image (romfs=), shaders, texture cache, saves and fonts, each as the TOTK_* variable it stands for unless that is
// already set (a TOTK_* line sets one directly).
static char g_exefs[4096];
#ifdef _WIN32
// The settings file of folder dir: ultrainstincttears.cfg, or the name from before the rename (ultratears.cfg), which is
// then copied to the new name (the old file stays as a backup and is no longer read). NULL: neither exists.
static FILE *open_cfg(const char *dir, char *cfg, size_t cap) {
    snprintf(cfg, cap, "%s\\ultrainstincttears.cfg", dir);
    FILE *f = fopen(cfg, "r");
    if (f) return f;
    char old[MAX_PATH + 32];
    snprintf(old, sizeof old, "%s\\ultratears.cfg", dir);
    if (GetFileAttributesA(old) == INVALID_FILE_ATTRIBUTES) return NULL;
    if (CopyFileA(old, cfg, TRUE)) {
        fprintf(stderr, "[totk] settings: copied %s to %s (the old file is kept as a backup)\n", old, cfg);
        return fopen(cfg, "r");
    }
    fprintf(stderr, "[totk] settings: could not copy %s to the new name (error %lu): reading it as it is\n", old,
            (unsigned long)GetLastError());
    snprintf(cfg, cap, "%s", old);
    return fopen(cfg, "r");
}
#endif
// [UIT 0170] the settings file this run read ("" when there is none): the in-game overlay saves its changes there
static char g_cfg_path[4096];
const char *uit_cfg_path(void) { return g_cfg_path; }
/* [UIT 0511] The settings whose launcher default is On with a value the code must see (settings.ini "default = on",
   "on = 1", or "env_default = yes"): the launcher writes no line for a default, so without this a fresh install ran them
   Off while the launcher showed On. Each is set only when neither the environment nor ultrainstincttears.cfg set it
   (build/uit_defaults.h, made from launcher/settings.ini by tools/uit_defaults.py; a player's Off is written as 0). */
#if __has_include("uit_defaults.h")
#include "uit_defaults.h"
#else
static const char *const uit_default_env[][2] = {{0, 0}};   /* (a build without tools/build_game.py) */
static const char *const uit_fixed_keys[] = {0};
#endif
/* [UIT 0513] A setting the launcher no longer shows (launcher/fixed-settings.ini): its line in an older
   ultrainstincttears.cfg is ignored, so every install runs the fixed value (the environment still sets it). */
static int g_fixed_skipped;
static inline int fixed_key(const char *k) {
    for (int i = 0; uit_fixed_keys[i]; i++)
        if (!strcmp(k, uit_fixed_keys[i])) return 1;
    return 0;
}
static void apply_default_env(void) {
    int n = 0;
    char said[1024];
    size_t o = 0;
    said[0] = 0;
    for (int i = 0; uit_default_env[i][0]; i++) {
        if (getenv(uit_default_env[i][0])) continue;
        setenv(uit_default_env[i][0], uit_default_env[i][1], 0);
        n++;
        if (o + 48 < sizeof said) o += (size_t)snprintf(said + o, sizeof said - o, "%s%s=%s", o ? " " : "", uit_default_env[i][0] + 5, uit_default_env[i][1]);
    }
    if (g_fixed_skipped)
        fprintf(stderr, "[totk] [UIT 0513] %d line(s) in ultrainstincttears.cfg for settings that are now fixed were ignored\n", g_fixed_skipped);
    if (n) fprintf(stderr, "[totk] [UIT 0511] %d default(s) from the launcher's settings (not in ultrainstincttears.cfg): %s\n", n, said);
}
static const char *default_exefs(void) {
    const char *exefs = "data/exefs";
#ifdef _WIN32
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, sizeof path);
    char *slash = n && n < sizeof path ? strrchr(path, '\\') : NULL;
    if (!slash) return exefs;
    *slash = 0;
    char cfg[MAX_PATH + 32];
    FILE *f = open_cfg(path, cfg, sizeof cfg);
    if (!f && (slash = strrchr(path, '\\')) && !_stricmp(slash, "\\build")) {   // build\\UltraInstinctTears.exe: the folder above
        *slash = 0;
        f = open_cfg(path, cfg, sizeof cfg);
    }
    if (!SetCurrentDirectoryA(path)) fprintf(stderr, "[totk] cannot enter %s\n", path);
    if (f) {
        char line[4600];
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            char *eq = strchr(line, '=');
            if (!eq || line[0] == '#') continue;
            *eq = 0;
            static const char *const keys[][2] = {   // the file's names -> the runtime's variables
                {"romfs", "TOTK_ROMFS"}, {"shaders", "TOTK_SHADER_DIR"}, {"textures", "TOTK_BC7_DIR"},
                {"saves", "TOTK_PROFILE_DIR"}, {"fonts", "TOTK_SHARED_FONTS"}};
            if (!strcmp(line, "exefs")) snprintf(g_exefs, sizeof g_exefs, "%s", eq + 1), exefs = g_exefs;
            else if (!strncmp(line, "TOTK_", 5) && fixed_key(line)) g_fixed_skipped++;   // [UIT 0513]
            else if (!strncmp(line, "TOTK_", 5)) setenv(line, eq + 1, 0);
            else
                for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++)
                    if (!strcmp(line, keys[i][0])) setenv(keys[i][1], eq + 1, 0);
        }
        fclose(f);
        snprintf(g_cfg_path, sizeof g_cfg_path, "%s", cfg);
        fprintf(stderr, "[totk] game folder %s (%s)\n", path, cfg);
    } else
        fprintf(stderr, "[totk] game folder %s (no ultrainstincttears.cfg: setup.py's layout)\n", path);
#endif
    return exefs;
}

/* [UIT 0471] TOTK_NV_SHADER_CACHE (launcher: Performance > Shaders > Keep NVIDIA's shader cache with the game; on by
   default; =0 leaves the driver's own place): NVIDIA's driver keeps the shaders it compiled for the game in its own
   cache folder, shared with every other program and limited in size (1 GB by default), so other games and a small
   limit push the game's shaders out and they are compiled again in play. Before the Vulkan driver is loaded (it reads
   them when it starts), __GL_SHADER_DISK_CACHE_PATH points that cache at data\nvidia-shader-cache in the game folder
   (made here, empty: the driver fills it; nothing is shipped or downloaded) and __GL_SHADER_DISK_CACHE_SIZE raises
   its limit to 10 GiB. A value the player set already is kept. Other drivers do not read these names. If the folder
   cannot be made, nothing is set (the driver turns its cache off for a path that does not exist). The idea comes from
   the Triforce project's notes; written anew. */
#ifdef _WIN32
#include <direct.h>
#define NVC_MKDIR(p) _mkdir(p)
#define NVC_SEP "\\"
#else
#include <sys/stat.h>
#include <unistd.h>
#define NVC_MKDIR(p) mkdir((p), 0755)
#define NVC_SEP "/"
#endif
#define NVC_SIZE "10737418240"
void nv_present_apply(void);   // nv_profile.c
static void nv_shader_cache(void) {
    const char *e = getenv("TOTK_NV_SHADER_CACHE");
    if (e && e[0] == '0' && !e[1]) {
        fprintf(stderr, "[totk] [UIT 0471] NVIDIA shader cache: the driver's own folder (TOTK_NV_SHADER_CACHE=0)\n");
        return;
    }
    const char *have = getenv("__GL_SHADER_DISK_CACHE_PATH");
    char dir[4200];
    if (have && *have) snprintf(dir, sizeof dir, "%s", have);
    else {
        char cwd[4096];
#ifdef _WIN32
        DWORD n = GetCurrentDirectoryA(sizeof cwd, cwd);
        if (!n || n >= sizeof cwd) cwd[0] = 0;
#else
        if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
#endif
        if (!cwd[0]) { fprintf(stderr, "[totk] [UIT 0471] NVIDIA shader cache: the game folder is unknown: the driver's own folder\n"); return; }
        char data[4110];
        snprintf(data, sizeof data, "%s" NVC_SEP "data", cwd);
        snprintf(dir, sizeof dir, "%s" NVC_SEP "nvidia-shader-cache", data);
        NVC_MKDIR(data);   // (exists after setup)
        NVC_MKDIR(dir);
#ifdef _WIN32
        DWORD a = GetFileAttributesA(dir);
        int ok = a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
        struct stat st;
        int ok = !stat(dir, &st) && S_ISDIR(st.st_mode);
#endif
        if (!ok) { fprintf(stderr, "[totk] [UIT 0471] NVIDIA shader cache: cannot make %s: the driver's own folder\n", dir); return; }
        setenv("__GL_SHADER_DISK_CACHE_PATH", dir, 0);
    }
    const char *sz = getenv("__GL_SHADER_DISK_CACHE_SIZE");
    if (!sz || !*sz) setenv("__GL_SHADER_DISK_CACHE_SIZE", NVC_SIZE, 0);
    sz = getenv("__GL_SHADER_DISK_CACHE_SIZE");
    fprintf(stderr, "[totk] [UIT 0471] NVIDIA shader cache: %s (%s), up to %s bytes%s (TOTK_NV_SHADER_CACHE=0: the driver's own folder)\n", dir,
            have && *have ? "the folder already set" : "in the game folder", sz ? sz : "?", sz && strcmp(sz, NVC_SIZE) ? " (the size already set)" : "");
}

int main(int argc, char **argv) {
    setvbuf(stderr, NULL, _IONBF, 0);
    plat_init();   // [UIT 0259] first: it may point stderr at lasrecomp.log, which then gets the version line too
    fprintf(stderr, "Ultra Instinct Tears %s (commit %s)\n", ULTRS_VERSION, ULTRS_COMMIT);   // first line of every log
    if (argc > 2) { fprintf(stderr, "usage: UltraInstinctTears [exefs dir]\n"); return 2; }
    const char *exefs = argc == 2 ? argv[1] : default_exefs();
    apply_default_env();   // [UIT 0511] after the settings file: what it lacks gets the launcher's default
    plat_log_settings();   // [UIT 0362] the settings file's TOTK_LOG_UNBUFFERED
    nv_shader_cache();   // [UIT 0471] before anything loads the Vulkan driver (window_init)
    nv_present_apply();   // [UIT 0567] TOTK_NV_PRESENT, likewise
    plat_crash_handler_install();
    if (!g_window) {
#ifdef _WIN32
        for (uint64_t a = GUEST_LO; a < GUEST_HI;) {   // what already occupies the window
            MEMORY_BASIC_INFORMATION mi;
            if (!VirtualQuery((void *)(uintptr_t)a, &mi, sizeof mi)) break;
            if (mi.State != MEM_FREE)
                fprintf(stderr, "  occupied %llx +%llx state %lx type %lx\n", (unsigned long long)(uintptr_t)mi.BaseAddress,
                        (unsigned long long)mi.RegionSize, mi.State, mi.Type);
            a = (uint64_t)(uintptr_t)mi.BaseAddress + mi.RegionSize;
        }
#endif
        runtime_fail("cannot reserve the guest address window");
    }
    uint64_t t0 = runtime_now_ns();
    loader_load(exefs);
    dispatch_init();
    uit_lift_init();   // [UIT 0070] what the lift found in this main (quality reduction, FXAA, LOD, shadow size)
    fprintf(stderr, "[totk] modules loaded and linked in %.0f ms\n", (runtime_now_ns() - t0) / 1e6);

    runtime_profiler_start();

    // The window takes the main thread (SDL wants its events there); the game gets its own. TOTK_HEADLESS=1: no
    // window, no sound device, the game on the main thread (automated runs).
    const char *headless = getenv("TOTK_HEADLESS");
    if (headless && strcmp(headless, "0")) game_main(NULL);
    if (!window_init()) runtime_fail("window (TOTK_HEADLESS=1 runs without one)");
    uit_playtime_start();   // [UIT 0481] play time across runs (<profile>/playtime.txt): not for headless runs
    pthread_attr_t a;
    pthread_attr_init(&a);
    // the host stack under the main guest thread's calls: [UIT 0121] Windows 64 MiB reserved, committed as used
    size_t ss = plat_guest_stack_size(16 << 20);
    if (ss) pthread_attr_setstacksize(&a, ss);
    pthread_t t;
    if (pthread_create(&t, &a, game_main, NULL)) runtime_fail("game thread");
    window_loop();
}

static void *game_main(void *unused) {
    (void)unused;
    plat_guest_thread_init();   // [UIT 0121]
    { int plat_thread_game(void); plat_thread_game(); }   // [UIT 0089] TOTK_HYBRID_PLACEMENT: performance cores (hybrid CPUs)
    runtime_memory_init();
    host_services_register();
    uint32_t main_handle = svc_thread_main_init();
    Cpu *c = guest_cpu_new(runtime_main_stack(0x100000), guest_tls_alloc());   // main.npdm: 1 MiB main stack
    guest_cpu_set(c);
    runtime_thread_bind_cpu(c);   // [UIT 0076] Cpu.thread: the switch points find the thread object

    uint64_t start = (uint64_t)(uintptr_t)runtime_symbol("_ZN2nn4init5StartEmmPFvvES2_S2_");
    if (!start) runtime_fail("nn::init::Start not found");
    uint64_t ready = hle_register("host_loader_ready", loader_ready);
    uint64_t inits = hle_register("host_module_inits", module_inits);
    uint64_t finis = hle_register("host_module_finis", module_finis);
    fprintf(stderr, "[totk] ENTER nn::init::Start\n");
    GCALL(start, main_handle, 0, ready, inits, finis);
    runtime_fail("SDK Start unexpectedly returned");
}
