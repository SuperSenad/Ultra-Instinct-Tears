/* [UIT 0481] Play time: how long the player has spent in the game across runs, shown on the launcher's Play tab. The
 * game keeps none a player can see, so it is counted here. One host thread wakes every second and adds the time since
 * its last wake when the window has the focus (uit_bg_away) and a frame was shown meanwhile (vkb_frame), at most 2 s
 * a wake: the shader warm-up before the first frame, a window in the background and a hung game do not count; a PC
 * that slept with the game open adds 2 s, not the night. The total is <profile>/playtime.txt ("total_seconds <n>"),
 * next to the saves, written whole through a temporary file every 30 s while it grows and once more at exit
 * (window_sdl.c window_exit); a crash loses at most 30 s. A file that does not read as that is kept as
 * playtime.txt.bad and the count starts again from zero. */
#include "uit_playtime.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "host.h"
#include "../gfx/uit_frametime.h"

uint64_t vkb_frame(void);   /* presents so far (src/gfx/backend_vk.c) */

const char *runtime_profile_dir(void);

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t total_ms, saved_ms;
static int loaded;   /* 1: read (or missing), -1: no profile folder */
static char path[4200];

static int replace_file(const char *tmp, const char *dst) {
#ifdef _WIN32
    return MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;   /* rename never replaces */
#else
    return rename(tmp, dst);
#endif
}

static void load(void) {
    if (loaded) return;
    const char *dir = runtime_profile_dir();
    if (!dir || !*dir || snprintf(path, sizeof path, "%s/playtime.txt", dir) >= (int)sizeof path) {
        loaded = -1;
        fprintf(stderr, "[totk] play time: no profile folder: not counted\n");
        return;
    }
    loaded = 1;
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "[totk] play time: no %s yet: counting from zero\n", path); return; }
    char t[128];
    size_t n = fread(t, 1, sizeof t, f);
    fclose(f);
    uint64_t s = 0;
    if (n < sizeof t && uit_pt_parse(t, n, &s)) {
        total_ms = saved_ms = s * 1000;
        char h[32];
        uit_pt_text(h, s);
        fprintf(stderr, "[totk] play time: %s before this run\n", h);
        return;
    }
    char bad[4300];
    snprintf(bad, sizeof bad, "%s.bad", path);
    remove(bad);
    int kept = !rename(path, bad);
    fprintf(stderr, "[totk] play time: %s does not read as \"total_seconds <n>\": %s, counting from zero\n", path,
            kept ? "kept as playtime.txt.bad" : "could not keep a copy");
}

static void save_locked(void) {
    if (loaded != 1 || total_ms / 1000 == saved_ms / 1000) return;
    const char *dir = runtime_profile_dir();
    mkdir(dir, 0700);
    char tmp[4300], b[48];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    size_t n = uit_pt_format(b, total_ms / 1000);
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(b, 1, n, f) == n;
    if (f) ok &= fclose(f) == 0;
    if (ok && !replace_file(tmp, path)) saved_ms = total_ms;
    else { remove(tmp); fprintf(stderr, "[totk] play time: could not write %s\n", path); }
}

void uit_playtime_save(void) {
    pthread_mutex_lock(&lock);
    save_locked();
    pthread_mutex_unlock(&lock);
}

static void *run(void *arg) {
    (void)arg;
    uint64_t last = runtime_now_ns(), frames = vkb_frame(), since_save = 0;
    for (;;) {
        struct timespec ts = {1, 0};
        nanosleep(&ts, NULL);
        uint64_t now = runtime_now_ns(), f = vkb_frame();
        uint64_t add = uit_pt_tick((now - last) / 1000000u, !uit_bg_away(), f != frames);
        last = now, frames = f;
        pthread_mutex_lock(&lock);
        total_ms += add;
        since_save += add;
        if (since_save >= UIT_PT_SAVE_EVERY_MS) since_save = 0, save_locked();
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}

void uit_playtime_start(void) {
    pthread_mutex_lock(&lock);
    load();
    int ok = loaded == 1;
    pthread_mutex_unlock(&lock);
    pthread_t t;
    if (ok && !pthread_create(&t, NULL, run, NULL)) pthread_detach(t);
}
