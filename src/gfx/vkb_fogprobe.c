// [UIT 0494] The fog probe (see vkb_fogprobe.h): reads draws, writes a log, changes nothing.
#include "vkb_fogprobe.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

#include "../runtime/logline.h"

enum { GROUPS = 96, SEEN = 1024, KEYLEN = 12, BYTES_MAX = 4096 };
typedef struct {
    char fs[KEYLEN + 1], vs[KEYLEN + 1];
    uint64_t rt, d;
    uint32_t rt_fmt, w, h, d_fmt;
    uint8_t z[3], b[6];
    int ncb;
    struct { uint8_t slot; uint32_t size; uint64_t hash; float v[4 * 64]; int nv; } cb[VKB_FOG_CB];
    uint32_t n;
} group_t;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_f;
static int g_open_tried, g_vec4 = -1;
static double g_every = -1, g_last;   // seconds between frames written; when the last one started
static uint64_t g_frame;              // the frame being collected (0: none)
static double g_frame_wall;
static group_t g_g[GROUPS];
static int g_ng;
static uint32_t g_draws, g_over;
static struct { char fs[KEYLEN + 1]; uint8_t slot; uint64_t hash; } g_seen[SEEN];   // the V lines written last
static int g_nseen;

int vkb_fog_probe_on(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("TOTK_FOG_PROBE"); on = e && *e == '1'; }
    return on;
}

static uint64_t fnv(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}
static void key12(char *out, const char *k) {
    if (!k || !*k) { strcpy(out, "-"); return; }
    size_t n = strlen(k) < KEYLEN ? strlen(k) : KEYLEN;
    memcpy(out, k, n);
    out[n] = 0;
}
static void settings(void) {
    if (g_every < 0) {
        const char *e = getenv("TOTK_FOG_PROBE_EVERY");
        g_every = e && *e ? atof(e) : 2.0;
        if (g_every < 0) g_every = 2.0;
    }
    if (g_vec4 < 0) {
        const char *e = getenv("TOTK_FOG_PROBE_VEC4");
        g_vec4 = e && *e ? atoi(e) : 8;
        if (g_vec4 < 0) g_vec4 = 8;
        if (g_vec4 > 64) g_vec4 = 64;
    }
}
static void at_exit(void) { vkb_fog_flush(); }
static int open_log(double wall) {
    if (g_f) return 1;
    if (g_open_tried) return 0;
    g_open_tried = 1;
    time_t t = (time_t)wall;
    struct tm tm = *localtime(&t);
#ifdef _WIN32
    _mkdir("diag");
#else
    mkdir("diag", 0755);
#endif
    char path[96];
    snprintf(path, sizeof path, "diag/fog-probe-%04d%02d%02d-%02d%02d%02d.txt", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec);
    g_f = fopen(path, "w");
    if (!g_f) { uit_logline("[UIT 0494] fog probe: cannot write %s", path); return 0; }
    uit_logline("[UIT 0494] fog probe: blended draws into the scene colour go to %s (the picture is not changed)", path);
    fprintf(g_f, "# fog probe (TOTK_FOG_PROBE): one frame every %g s; F frame time passes draws / P pass / V values\n", g_every);
    atexit(at_exit);
    return 1;
}
static void stamp(char *out, size_t n, double wall) {
    time_t t = (time_t)wall;
    struct tm tm = *localtime(&t);
    int ms = (int)((wall - (double)t) * 1000.0);
    if (ms < 0) ms = 0;
    if (ms > 999) ms = 999;
    snprintf(out, n, "%02d:%02d:%02d.%03d", tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
}
static int seen_same(const char *fs, uint8_t slot, uint64_t hash) {   // and remember it
    for (int i = 0; i < g_nseen; i++)
        if (g_seen[i].slot == slot && !strcmp(g_seen[i].fs, fs)) {
            if (g_seen[i].hash == hash) return 1;
            g_seen[i].hash = hash;
            return 0;
        }
    int i = g_nseen < SEEN ? g_nseen++ : (int)(hash % SEEN);   // full: one is forgotten (its next V line comes again)
    strcpy(g_seen[i].fs, fs);
    g_seen[i].slot = slot;
    g_seen[i].hash = hash;
    return 0;
}

static void flush_locked(void) {
    if (!g_frame || !g_f) { g_frame = 0, g_ng = 0, g_draws = 0, g_over = 0; return; }
    char ts[16];
    stamp(ts, sizeof ts, g_frame_wall);
    fprintf(g_f, "F %llu %s passes %d draws %u%s\n", (unsigned long long)g_frame, ts, g_ng, g_draws, g_over ? " (more passes not listed)" : "");
    for (int i = 0; i < g_ng; i++) {
        const group_t *g = &g_g[i];
        char cbs[256] = "";
        size_t m = 0;
        for (int c = 0; c < g->ncb && m < sizeof cbs - 40; c++)
            m += (size_t)snprintf(cbs + m, sizeof cbs - m, "%sc%u:%u#%08llx", c ? "," : "", g->cb[c].slot, g->cb[c].size,
                                  (unsigned long long)(g->cb[c].hash & 0xffffffffull));
        char d[40];
        if (g->d) snprintf(d, sizeof d, "%llu:%u", (unsigned long long)g->d, g->d_fmt);
        else strcpy(d, "-");
        fprintf(g_f, "P %s %s n=%u rt=%llu:%u:%ux%u d=%s z=%u%u%u b=%u/%u/%u,%u/%u/%u cb=%s\n", g->fs, g->vs, g->n,
                (unsigned long long)g->rt, g->rt_fmt, g->w, g->h, d, g->z[0], g->z[1], g->z[2], g->b[0], g->b[1], g->b[2], g->b[3],
                g->b[4], g->b[5], g->ncb ? cbs : "-");
    }
    for (int i = 0; i < g_ng; i++) {
        const group_t *g = &g_g[i];
        for (int c = 0; c < g->ncb; c++) {
            if (!g->cb[c].nv || seen_same(g->fs, g->cb[c].slot, g->cb[c].hash)) continue;
            fprintf(g_f, "V %s c%u#%08llx", g->fs, g->cb[c].slot, (unsigned long long)(g->cb[c].hash & 0xffffffffull));
            for (int k = 0; k < g->cb[c].nv; k++) fprintf(g_f, "%s%.5g", k % 4 ? " " : " | ", g->cb[c].v[k]);
            fputc('\n', g_f);
        }
    }
    fflush(g_f);
    g_frame = 0, g_ng = 0, g_draws = 0, g_over = 0;
}
void vkb_fog_flush(void) {
    pthread_mutex_lock(&g_mu);
    flush_locked();
    pthread_mutex_unlock(&g_mu);
}

static int same(const group_t *g, const vkb_fog_draw *d, const char *fs, const char *vs) {
    return g->rt == d->rt_serial && g->d == d->d_serial && g->z[0] == d->dt && g->z[1] == d->dw && g->z[2] == d->df &&
           g->b[0] == d->src_rgb && g->b[1] == d->dst_rgb && g->b[2] == d->eq_rgb && g->b[3] == d->src_a &&
           g->b[4] == d->dst_a && g->b[5] == d->eq_a && !strcmp(g->fs, fs) && !strcmp(g->vs, vs);
}

void vkb_fog_note(const vkb_fog_draw *d, uint64_t frame, double wall) {
    if (!d || !frame) return;
    pthread_mutex_lock(&g_mu);
    settings();
    if (frame != g_frame) {
        if (g_frame && frame < g_frame) { pthread_mutex_unlock(&g_mu); return; }   // a late draw of a frame already written
        if (g_frame) flush_locked();
        // a new frame: collected when it is time for the next one, else left out
        static uint64_t skipped_frame;
        if (frame == skipped_frame || (g_last > 0 && wall - g_last < g_every)) { skipped_frame = frame; pthread_mutex_unlock(&g_mu); return; }
        if (!open_log(wall)) { pthread_mutex_unlock(&g_mu); return; }
        g_frame = frame, g_frame_wall = wall, g_last = wall;
    }
    g_draws++;
    char fs[KEYLEN + 1], vs[KEYLEN + 1];
    key12(fs, d->fs_key);
    key12(vs, d->vs_key);
    for (int i = 0; i < g_ng; i++)
        if (same(&g_g[i], d, fs, vs)) { g_g[i].n++; pthread_mutex_unlock(&g_mu); return; }
    if (g_ng == GROUPS) { g_over++; pthread_mutex_unlock(&g_mu); return; }
    group_t *g = &g_g[g_ng++];   // the pass's first draw: its buffers as this draw reads them
    memset(g, 0, sizeof *g);
    strcpy(g->fs, fs);
    strcpy(g->vs, vs);
    g->rt = d->rt_serial, g->rt_fmt = d->rt_fmt, g->w = d->w, g->h = d->h, g->d = d->d_serial, g->d_fmt = d->d_fmt;
    g->z[0] = d->dt, g->z[1] = d->dw, g->z[2] = d->df;
    g->b[0] = d->src_rgb, g->b[1] = d->dst_rgb, g->b[2] = d->eq_rgb, g->b[3] = d->src_a, g->b[4] = d->dst_a, g->b[5] = d->eq_a;
    g->n = 1;
    for (int c = 0; c < d->ncb && c < VKB_FOG_CB; c++) {
        uint32_t size = d->cb[c].size, n = size < BYTES_MAX ? size : BYTES_MAX;
        g->cb[g->ncb].slot = d->cb[c].slot;
        g->cb[g->ncb].size = size;
        if (d->cb[c].p && n) {
            g->cb[g->ncb].hash = fnv(d->cb[c].p, n);
            uint32_t nv = (uint32_t)g_vec4 * 4;
            if (nv > n / 4) nv = n / 4;
            memcpy(g->cb[g->ncb].v, d->cb[c].p, nv * 4);
            g->cb[g->ncb].nv = (int)nv;
        }
        g->ncb++;
    }
    pthread_mutex_unlock(&g_mu);
}

void vkb_fog_test_setup(FILE *f, double every, int vec4) {
    pthread_mutex_lock(&g_mu);
    g_f = f, g_open_tried = 1, g_every = every, g_vec4 = vec4, g_last = 0, g_frame = 0, g_ng = 0, g_nseen = 0;
    pthread_mutex_unlock(&g_mu);
}
