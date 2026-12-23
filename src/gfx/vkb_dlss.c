// DLSS in the replay (see src/vk/dlss.h): the game's own upscale draw (FSR 1 EASU, scene -> the 1920x1080 canvas,
// before the HUD) becomes camera motion vectors + DLSS + a blit into the canvas.
//
// What DLSS needs, and where it comes from (the method follows MacNativeGames' TOTK temporal upscaler,
// games/totk/runtime/totk_taa.m and nvn_mtl.m, MIT; this is a new Vulkan implementation):
//  - colour: the composed scene (shader 0ac9a549..., before FXAA), else the EASU draw's own source;
//  - depth: the G-buffer pass's D32 depth (the first pass with 3+ colour targets and a same-size D32 depth);
//  - motion: TOTK has none; made from depth and the camera (vertex uniform c1 of that first G-buffer draw: its
//    view-projection, near, far, fov) by src/vk/shaders/dlss_mv.comp; moving objects get no motion of their own;
//  - jitter: Halton (2, 3), added to the viewport of every draw on the G-buffer depth (no shader changes): the picture
//    moves by (jx, jy) render pixels; DLSS is told that same shift (vkb_dlss_math.h: the sign was checked against a
//    running sl.dlss by others and matches FSR 2's convention; TOTK_DLSS_JITTER_SIGN=-1 flips it for an A/B), and the
//    motion vectors are taken at the unjittered position (dlss_mv.comp, [UIT 0161]);
//  - exposure: DLSS's auto exposure for the HDR variant of the upscale shader.
//
// Threads (vkb_mt.c): the walk sees every draw in order before the chunks are recorded, possibly on several threads.
// The camera, the jitter phase and the reprojection are decided in the walk (role 1) and handed to the recording
// (role 0) through a small table keyed by the draw's payload; one thread (role 2) does both. What the draw state
// carries (vkb_dl_state) is updated identically by all of them, so each chunk starts with the right one.
//
// [UIT 0160] The walk has no images (it runs before the chunks are recorded, and images are made by the recording), so
// it checks the upscale draw by the textures' descriptors (sizes from the texture registry); the recording checks it
// again with the images. Before 0160 the walk required the source image, never had it, and so never accepted the
// draw: with more than one recording thread (the default from 4 processors) DLSS never ran and said nothing, while
// the walk still jittered the scene (the game's own upscale then showed the jitter as a shake). Now:
//  - every frame DLSS keeps the game's upscale has a reason (vkb_dlss_math.h DLR_*), logged once each and counted;
//  - the scene is jittered only while DLSS replaces the upscale (the last frame was accepted, no failure since);
//  - when the recording refuses a frame the walk accepted, the walk resets the history and waits ~5 s.
#include "vkb.h"
#include "../vk/dlss.h"
#include "../vk/dlss_mv_spv.h"
#include "../vk/dlss_sharpen_spv.h"   // [UIT 0483]
#include "../vk/vk_fsr3.h"   // [UIT 0487]
#include "../vk/vk_fg.h"   // [UIT 0574]
uint64_t runtime_now_ns(void);
#include "vkb_mvprobe.h"
#include "vkb_dlss_math.h"
#include "vkb_hdr.h"   // [UIT 0492]
#include "vkb_mvfit.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/logline.h"   // [UIT 0362] uit_logline: one write per line
#define DLOG(...) uit_logline("[totk-dlss] " __VA_ARGS__)

static const char K_EASU_HDR[] = "ac58fc18eda5f387", K_EASU[] = "a3a570eb159202f1", K_COMPOSE[] = "0ac9a54938974396";
enum { NVN_FMT_D32F = 0x34 };

int vkb_dl_on(void) { return dlss_available(); }
int vkb_dl_easu(const char *key) {
    if (!key) return 0;
    if (!strncmp(key, K_EASU_HDR, 16)) return 2;
    return !strncmp(key, K_EASU, 16);
}

static int env_int(const char *n, int def) { const char *e = getenv(n); return e && *e ? atoi(e) : def; }
// TOTK_DLSS_DEBUG_MV=1: a line every 300 frames (camera source, history resets and why, camera speed, jitter);
// 2: also shows the motion vectors in place of the DLSS picture (0.5 + motion / 32 px in red / green, see dlss_mv.comp)
static int mv_capture(void);
static int debug_mv(void) {
    static int v = -1;
    if (v < 0) {
        v = env_int("TOTK_DLSS_DEBUG_MV", 0);
        if (!v && mv_capture()) v = 1;   // [UIT 0464] the capture logs the [debug-mv] lines too
        if (v) DLOG("TOTK_DLSS_DEBUG_MV=%d", v);
    }
    return v;
}

// [UIT 0464] TOTK_DLSS_MV_CAPTURE=1 (Advanced > Developer tools > DLSS internals > DLSS motion capture): the check of the game's render
// targets for a motion buffer (vkb_mvfit.h) runs on every second DLSS frame and logs every step ("motion check"), with
// the render target survey and the [debug-mv] lines; nothing on screen changes.
// [UIT 0465] TOTK_DLSS_GAME_MV=1 (Advanced > Developer tools > DLSS internals > Game motion buffer for DLSS): the check runs quietly (every
// fourth DLSS frame) and, once a target is confirmed in this run, dlss_mv.comp takes moving things' motion from it; the
// camera-only vectors stay everywhere else, and whenever nothing is confirmed (or a confirmed target stops matching).
static int mv_capture(void) {
    static int v = -1;
    if (v < 0) { v = env_int("TOTK_DLSS_MV_CAPTURE", 0) == 1; if (v) DLOG("TOTK_DLSS_MV_CAPTURE=1: the game's render targets are checked for motion data on every second DLSS frame (log only; \"motion check\" lines)"); }
    return v;
}
static int game_mv(void) {
    static int v = -1;
    if (v < 0) { v = env_int("TOTK_DLSS_GAME_MV", 0) == 1; if (v) DLOG("TOTK_DLSS_GAME_MV=1: a game motion buffer is used for moving things once the check confirms one in this run; until then camera motion only"); }
    return v;
}
static int mv_check(void) { return mv_capture() || game_mv(); }

// [perf-mt] TOTK_DLSS_MV_PROBE=1: log the frame's render target sets on a few frames (vkb_mvprobe.h); log only
static int mv_probe(void) { static int v = -1; if (v < 0) { v = env_int("TOTK_DLSS_MV_PROBE", 0) == 1 || mv_capture(); if (v) DLOG("TOTK_DLSS_MV_PROBE=1: the render targets of frames 600, 601 and every 3600th are logged (log only)"); } return v; }
static mvp_state g_probe;
static pthread_mutex_t g_probe_mu = PTHREAD_MUTEX_INITIALIZER;
static void probe_draw(const vkb_dl_state *st, const vkb_dl_in *d) {
    const p_set_rt *rt = d->rt;
    mvp_rt r;
    memset(&r, 0, sizeof r);
    r.n = rt->n < 0 ? 0 : rt->n > 8 ? 8 : rt->n;
    for (int i = 0; i < r.n; i++) if (rt->color[i]) {
        const tex_t *t = rt->color[i];
        r.fmt[i] = (uint32_t)t->d.format; r.w[i] = t->d.width; r.h[i] = t->d.height; r.ser[i] = t->serial;
    }
    if (rt->depth) { r.dfmt = (uint32_t)rt->depth->d.format; r.dw = rt->depth->d.width; r.dh = rt->depth->d.height; r.dser = rt->depth->serial; }
    uint32_t sw = st->has_gdepth ? st->gdepth.d.width : 0, sh = st->has_gdepth ? st->gdepth.d.height : 0;
    char line[640], sum[256];
    pthread_mutex_lock(&g_probe_mu);
    int say = mvp_draw(&g_probe, vkb_frame(), &r, d->fs_key, sw, sh, line, sizeof line);
    int end = d->easu && mvp_frame_end(&g_probe, vkb_frame(), sum, sizeof sum);
    pthread_mutex_unlock(&g_probe_mu);
    if (say) DLOG("%s", line);
    if (end) DLOG("%s", sum);
}

// ---------------------------------------------------------------- walk -> recording
enum { R_GB = 1, R_EASU = 2, RING = 32 };
typedef struct {
    const uint8_t *a; uint64_t gen; int kind;
    int jit_on; float jx, jy;                                   // R_GB
    int ok, reset, why; float reproj[16], inv[16], nz, fz, fov; // R_EASU (why: DLR_*, 0 when ok)
    float ejx, ejy;
    uint32_t dmv_stamp, dmv_n;                                  // [UIT 0473] R_GB: the frame's stamp; R_EASU: and its redraws
} ring_e;
static ring_e g_ring[RING];
static unsigned g_ring_next;
static pthread_mutex_t g_ring_mu = PTHREAD_MUTEX_INITIALIZER;
static void ring_put(const ring_e *e) {
    pthread_mutex_lock(&g_ring_mu);
    for (int i = 0; i < RING; i++) if (g_ring[i].a == e->a) g_ring[i].a = NULL;
    g_ring[g_ring_next++ % RING] = *e;
    pthread_mutex_unlock(&g_ring_mu);
}
static int ring_take(const uint8_t *a, int kind, ring_e *out) {
    int found = 0;
    pthread_mutex_lock(&g_ring_mu);
    for (int i = 0; i < RING; i++)
        if (g_ring[i].a == a && g_ring[i].kind == kind) { *out = g_ring[i]; g_ring[i].a = NULL; found = 1; break; }
    pthread_mutex_unlock(&g_ring_mu);
    return found;
}

// ---------------------------------------------------------------- the walk's camera and jitter (one thread)
static struct {
    double cam[84], prev[84]; int cam_ok, prev_ok;
    unsigned jit_i, phases; double jx, jy; int jit_now;
    int easu_live;          // [UIT 0160] the last upscale draw was accepted: the scene may be jittered
    uint64_t gen, last_easu_frame; int backoff;
    uint32_t last_cw, last_ch;
    // statistics (TOTK_DLSS_DEBUG_MV): where the camera came from (0 the submit-time copy, 1 not captured, 2 dropped by a
    // GPU write, 3 another slot: 1..3 read live memory, which may already hold a later frame's camera), resets by reason
    unsigned src[4], frames, rs_prev, rs_gap, rs_size, rs_cut, jit; double speed, speed_max;
    // [UIT 0162] the status line (always, every STATUS_EVERY upscale draws while DLSS is the upscaler)
    struct { unsigned draws, acc, jit, mv_n, rs[4]; double jmax, mvmax; float rjx, rjy; unsigned evals0, kept0[DLR_N]; } st;
} W;

// [UIT 0160] recording -> walk: the recording refused a frame the walk accepted (reset and wait), and the counts of
// the status line (vkb_dlss.c status_line)
static atomic_int g_rec_bad;
static atomic_uint g_evals, g_kept[DLR_N];
static float jitter_sign(void);
static int jitter_wanted(void);

// [UIT 0162] One line every STATUS_EVERY upscale draws (~30 s at 60 fps), from the walk, whatever TOTK_DLSS_DEBUG_MV says:
//   "[totk-dlss] status: 1800 upscale draws: DLSS 1800, kept 0 (-); accepted 1800, jittered 1800 (max |j| 0.49 px, 18
//    phases, told (0.21, -0.17)); camera motion: 1650 frames moving, max 37.2 px; history resets: start 1, gap 0, size 0,
//    cut 2"
// DLSS is evaluated with non-zero motion when "camera motion" counts frames, and with jitter when "jittered" does. The
// motion is the camera's at 20 units (dlm_motion_max), what the motion-vector pass writes for a still world.
enum { STATUS_EVERY = 1800 };
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
// [UIT 0475] GPU time of the DLSS block (the motion vectors, DLSS, the copy to the canvas): a timestamp pair a frame in a
// ring, read a few frames later without waiting; mean and max in the status line. (Under g_mu.)
enum { DT_RING = 8 };
static VkQueryPool g_dtq;
static int g_dtq_tried;
static uint64_t g_dt_frame[DT_RING];   // the frame the pair was recorded in (0: free)
static unsigned g_dt_i;
static double g_dt_sum, g_dt_max, g_dt_ns_per_tick;
static unsigned g_dt_n;
static void dt_collect(void) {
    uint64_t now = vkb_frame();
    for (unsigned k = 0; k < DT_RING; k++) {
        if (!g_dt_frame[k] || now < g_dt_frame[k] + 4) continue;
        uint64_t t[2];
        VkResult r = vk.vkGetQueryPoolResults(vkc.device, g_dtq, k * 2, 2, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT);
        if (r == VK_NOT_READY && now < g_dt_frame[k] + 64) continue;
        g_dt_frame[k] = 0;
        if (r != VK_SUCCESS || t[1] <= t[0]) continue;
        double ms = (double)(t[1] - t[0]) * g_dt_ns_per_tick / 1e6;
        if (ms > 1000) continue;
        g_dt_sum += ms; g_dt_n++;
        if (ms > g_dt_max) g_dt_max = ms;
    }
}
static int dt_begin(VkCommandBuffer cb) {
    if (!g_dtq) {
        if (g_dtq_tried++) return -1;
        VkQueryPoolCreateInfo ci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = DT_RING * 2};
        if (vk.vkCreateQueryPool(vkc.device, &ci, NULL, &g_dtq) != VK_SUCCESS) { g_dtq = VK_NULL_HANDLE; return -1; }
        g_dt_ns_per_tick = vkc.props.limits.timestampPeriod;
    }
    dt_collect();
    unsigned k = g_dt_i % DT_RING;
    if (g_dt_frame[k]) return -1;   // not read yet: this frame goes untimed
    vk.vkCmdResetQueryPool(cb, g_dtq, k * 2, 2);
    vk.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, g_dtq, k * 2);
    return (int)k;
}
static void dt_end(VkCommandBuffer cb, int k) {
    if (k < 0) return;
    vk.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, g_dtq, (uint32_t)k * 2 + 1);
    g_dt_frame[k] = vkb_frame() ? vkb_frame() : 1;
    g_dt_i++;
}

static atomic_uint g_scene_reads;   /* [UIT 0485] below */
static void status_line(void) {
    if (++W.st.draws < STATUS_EVERY) return;
    char gt[96] = "";
    pthread_mutex_lock(&g_mu);   // [UIT 0475]
    if (g_dt_n) snprintf(gt, sizeof gt, "; DLSS block on the GPU: mean %.2f ms, max %.2f ms (%u frames)", g_dt_sum / g_dt_n, g_dt_max, g_dt_n);
    g_dt_sum = g_dt_max = 0; g_dt_n = 0;
    pthread_mutex_unlock(&g_mu);
    unsigned ev = atomic_load(&g_evals), kept = 0;
    char ks[256] = "";
    size_t kl = 0;
    for (int r = 1; r < DLR_N; r++) {
        unsigned k = atomic_load(&g_kept[r]), dk = k - W.st.kept0[r];
        W.st.kept0[r] = k;
        if (!dk) continue;
        kept += dk;
        int w = snprintf(ks + kl, sizeof ks - kl, "%s%s %u", kl ? ", " : "", dlm_reason(r), dk);
        if (w > 0 && (size_t)w < sizeof ks - kl) kl += (size_t)w;
    }
    DLOG("status: %u upscale draws: DLSS %u, kept %u (%s); accepted %u, jittered %u (max |j| %.2f px, %u phases, told "
         "(%.3f, %.3f), jitter %s, sign %+d); camera motion: %u frames moving, max %.1f px; history resets: start %u, gap %u, "
         "size %u, cut %u; scene sampled after DLSS %u (total)%s", W.st.draws, ev - W.st.evals0, kept, kl ? ks : "-", W.st.acc, W.st.jit, W.st.jmax, W.phases,
         W.st.rjx, W.st.rjy, jitter_wanted() ? "on" : "off (TOTK_DLSS_JITTER=0)", (int)jitter_sign(), W.st.mv_n, W.st.mvmax,
         W.st.rs[0], W.st.rs[1], W.st.rs[2], W.st.rs[3], atomic_load(&g_scene_reads), gt);
    W.st.evals0 = ev;
    W.st.draws = W.st.acc = W.st.jit = W.st.mv_n = 0;
    memset(W.st.rs, 0, sizeof W.st.rs);
    W.st.jmax = W.st.mvmax = 0;
}

static int camera_cut(void) {   // more than 8 units or 25 degrees in one frame
    double dx = W.cam[47] - W.prev[47], dy = W.cam[51] - W.prev[51], dz = W.cam[55] - W.prev[55];
    double f = W.cam[8] * W.prev[8] + W.cam[9] * W.prev[9] + W.cam[10] * W.prev[10];
    return sqrt(dx * dx + dy * dy + dz * dz) > 8.0 || f < cos(25.0 * M_PI / 180.0);
}

static int jitter_wanted(void) { static int v = -1; if (v < 0) v = env_int("TOTK_DLSS_JITTER", 1) != 0; return v; }
static float jitter_sign(void) { static int v; if (!v) v = env_int("TOTK_DLSS_JITTER_SIGN", 1) < 0 ? -1 : 1; return (float)v; }

static uint32_t dmv_walk_frame(int jittered);   // [UIT 0473] (below)
#include "uit_camjit.h"   // [UIT 0491]
// [UIT 0491] the game's thread (uit_camjit.c): may the camera be jittered now, and the scene size and phases to use
int vkb_dl_camjit_ready(uint32_t *cw, uint32_t *ch, unsigned *phases) {
    *cw = W.last_cw, *ch = W.last_ch, *phases = W.phases ? W.phases : 16;   // a benign race: read a frame late at worst
    return dlss_active() && jitter_wanted() && W.cam_ok && !W.backoff && W.easu_live && W.last_cw && W.last_ch;
}
static void walk_gb(const vkb_dl_in *d, ring_e *e) {   // the first G-buffer draw of a frame
    W.gen++;
    float c[84] = {0};
    W.cam_ok = 0;
    float cj_sx = 0, cj_sy = 0;
    int cj = 0, cj_mode = uit_camjit_wanted() && uit_camjit_available();   // [UIT 0491] the jitter is in the camera
    if (d->cam.addr && d->cam.size >= sizeof c) {
        vkb_ucap_read(d->cam.addr, c, sizeof c);
        if (cj_mode) cj = uit_camjit_take(d->cam.addr, c, &cj_sx, &cj_sy);   // the copy unjittered: the motion as before
        int why = vkb_ucap_on() ? vkb_ucap_why(d->cam.addr, sizeof c) : 1;
        W.src[why & 3]++;
        if (why && vkb_ucap_on()) {
            static unsigned told;
            if (told++ == 0)
                DLOG("the camera of a frame was read from live memory (%s), not the submit-time copy: if this repeats, DLSS motion "
                     "can lag a frame behind the picture (TOTK_DLSS_DEBUG_MV=1 counts it)",
                     why == 1 ? "not captured" : why == 2 ? "rewritten by the GPU" : "another slot");
        }
        int fin = 1;
        for (int i = 0; i < 84; i++) { if (!isfinite(c[i])) fin = 0; W.cam[i] = c[i]; }
        W.cam_ok = fin && c[56] > 0 && c[57] > c[56] && c[62] > 0 && c[70] > 0;
    }
    if (!W.cam_ok && d->cam.addr) {
        static unsigned told;
        if (told++ == 0)
            DLOG("the G-buffer pass's camera uniform does not look like a camera (near %g, far %g, c62 %g, fov %g, %u bytes): "
                 "DLSS keeps the game's upscale on such frames", c[56], c[57], c[62], c[70], (unsigned)d->cam.size);
    }
    if (W.backoff > 0) W.backoff--;
    int bad = atomic_exchange(&g_rec_bad, 0);
    if (bad) { W.prev_ok = 0; W.easu_live = 0; if (W.backoff < 300) W.backoff = 300; }
    // jitter only while DLSS replaces the game's upscale: the last upscale draw was accepted
    W.jit_now = dlss_active() && jitter_wanted() && W.cam_ok && !W.backoff && W.easu_live;
    if (cj_mode) {   // [UIT 0491] this frame's jitter is the offset its camera took (none: an unjittered frame); no viewport shift
        W.jit_now = W.jit_now && cj;
        W.jx = W.jit_now ? cj_sx * W.last_cw / 2.0 : 0;
        W.jy = W.jit_now ? -cj_sy * W.last_ch / 2.0 : 0;
        e->kind = R_GB; e->jit_on = 0; e->jx = e->jy = 0;
        e->dmv_stamp = dmv_walk_frame(0);   // per-draw motion stays off: its positions would carry the camera's offset
        return;
    }
    if (W.jit_now) {
        unsigned ph = W.phases ? W.phases : 16;
        W.jit_i = W.jit_i % ph + 1;
        dlm_jitter(W.jit_i, &W.jx, &W.jy);
    } else W.jx = W.jy = 0;
    e->kind = R_GB; e->jit_on = W.jit_now; e->jx = (float)W.jx; e->jy = (float)W.jy;
    e->dmv_stamp = dmv_walk_frame(W.jit_now);   // [UIT 0473]
}

static void walk_easu(uint32_t cw, uint32_t ch, uint32_t ow, uint32_t oh, ring_e *e) {
    e->kind = R_EASU; e->ok = 0;
    uint64_t fr = vkb_frame();
    e->why = !dlss_active() ? DLR_OFF : !W.cam_ok ? DLR_CAMERA : W.backoff ? DLR_BACKOFF : 0;
    if (e->why) { W.prev_ok = 0; W.easu_live = 0; return; }
    W.phases = dlm_phases(cw, ch, ow, oh);
    int r_prev = !W.prev_ok, r_gap = !r_prev && fr > W.last_easu_frame + 2, r_size = !r_prev && (cw != W.last_cw || ch != W.last_ch);
    int r_cut = !r_prev && camera_cut();
    int reset = r_prev || r_gap || r_size || r_cut;
    if (debug_mv()) {
        W.frames++; W.rs_prev += r_prev; W.rs_gap += r_gap; W.rs_size += r_size; W.rs_cut += r_cut; W.jit += W.jit_now;
        if (!r_prev) {
            double dx = W.cam[47] - W.prev[47], dy = W.cam[51] - W.prev[51], dz = W.cam[55] - W.prev[55], v = sqrt(dx * dx + dy * dy + dz * dz);
            W.speed += v; if (v > W.speed_max) W.speed_max = v;
        }
        if (W.frames >= 300) {
            DLOG("[debug-mv] %u frames: camera from the copy %u, live (not captured %u, GPU-written %u, other slot %u); resets: "
                 "start %u, frame gap %u, size change %u, camera cut %u; camera %.3f units/frame (max %.3f); jitter on %u, "
                 "%u phases, scene %ux%u", W.frames, W.src[0], W.src[1], W.src[2], W.src[3], W.rs_prev, W.rs_gap, W.rs_size,
                 W.rs_cut, W.speed / W.frames, W.speed_max, W.jit, W.phases, cw, ch);
            memset(W.src, 0, sizeof W.src);
            W.frames = W.rs_prev = W.rs_gap = W.rs_size = W.rs_cut = W.jit = 0; W.speed = W.speed_max = 0;
        }
    }
    double vc[16], vp[16], ic[16], m[16], mi[16];
    for (int i = 0; i < 16; i++) { vc[i] = W.cam[12 + i]; vp[i] = reset ? W.cam[12 + i] : W.prev[12 + i]; }
    if (!dlm_inv4(vc, ic)) { W.prev_ok = 0; W.easu_live = 0; e->why = DLR_MATRIX; return; }
    dlm_mul4(vp, ic, m);
    if (!dlm_inv4(m, mi)) for (int i = 0; i < 16; i++) mi[i] = i % 5 == 0;
    for (int i = 0; i < 16; i++) { e->reproj[i] = (float)m[i]; e->inv[i] = (float)mi[i]; }
    e->nz = (float)W.cam[56]; e->fz = (float)W.cam[57];
    e->fov = (float)(2.0 * atan(1.0 / fabs(W.cam[17] != 0 ? W.cam[17] : 1.0)));   // from the projection's y scale when it is there
    if (W.cam[70] > 0 && W.cam[70] < 3.2) e->fov = (float)W.cam[70];
    e->reset = reset; e->ok = 1; W.easu_live = 1;
    e->ejx = W.jit_now ? (float)W.jx : 0; e->ejy = W.jit_now ? (float)W.jy : 0;
    // [UIT 0162] the status line's counts
    W.st.acc++; W.st.rs[0] += r_prev; W.st.rs[1] += r_gap; W.st.rs[2] += r_size; W.st.rs[3] += r_cut;
    if (W.jit_now) {
        W.st.jit++;
        double j = fmax(fabs(W.jx), fabs(W.jy));
        if (j > W.st.jmax) W.st.jmax = j;
        dlm_jitter_report(W.jx, W.jy, jitter_sign(), &W.st.rjx, &W.st.rjy);
    }
    if (!reset) {
        double mv = dlm_motion_max(m, cw, ch, dlm_depth_at(W.cam[56], W.cam[57], 20));
        if (mv > 0.01) W.st.mv_n++;
        if (mv > W.st.mvmax) W.st.mvmax = mv;
    }
    memcpy(W.prev, W.cam, sizeof W.cam); W.prev_ok = 1;
    W.last_easu_frame = fr; W.last_cw = cw; W.last_ch = ch;
}

void vkb_dl_failed(void) {   // from the recording: an evaluate failed; the walk stays off for ~5 s
    dlss_note_failure();
    W.backoff = 300;   // (a benign race with the walk thread: it only delays or shortens the back-off by a frame)
}

// ---------------------------------------------------------------- Vulkan objects (lazily, any recording thread)
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkFormat fmt; VkImageUsageFlags usage; uint32_t w, h; } own_img;
enum { SETS = 16 };
static int g_ready;                       // 0 not tried, 1 ready, -1 failed
static VkDescriptorSetLayout g_dsl;
static VkPipelineLayout g_pl;
static VkPipeline g_pipe;
static VkSampler g_samp;
static VkDescriptorPool g_pool;
static VkDescriptorSet g_sets[SETS];
static unsigned g_set_i;
static own_img g_mv, g_mask, g_dc[2], g_out, g_mvcam;   // g_mvcam: [UIT 0465] the camera motion alone while merging
/* [UIT 0483] Sharpening after DLSS (TOTK_DLSS_SHARPNESS, Graphics > Upscaling > Sharpening after DLSS, live): the
   game's own sharpening sits in its FXAA, which DLSS's frames do not get, so DLSS's picture can look softer than the
   game's. RCAS (src/vk/shaders/dlss_sharpen.comp) from g_out into g_sh, which is then what goes to the canvas. */
static own_img g_sh;
static VkDescriptorSetLayout g_sh_dsl;
static VkPipelineLayout g_sh_pl;
static VkPipeline g_sh_pipe;
static VkDescriptorPool g_sh_pool;
static VkDescriptorSet g_sh_sets[SETS];
static unsigned g_sh_i;
static int g_sh_ready;   /* 0 not tried, 1 ready, -1 failed (no sharpening, said once) */
typedef struct { float amount[4]; int32_t size[2]; } sh_push;
static atomic_int g_sh_live = -1;   /* the overlay's value in thousandths; -1: TOTK_DLSS_SHARPNESS */
static float sharp_amount(void) {   /* 0 off .. 1 strongest; read each frame (live) */
    int l = atomic_load_explicit(&g_sh_live, memory_order_relaxed);
    if (l >= 0) return (float)l / 1000.0f;
    const char *e = getenv("TOTK_DLSS_SHARPNESS");
    float v = e && *e && *e != '-' ? (float)atof(e) : 0.0f;
    return v <= 0 ? 0.0f : v > 1 ? 1.0f : v;
}
float vkb_dl_sharpness(void) { return sharp_amount(); }
void vkb_dl_set_sharpness(float v) { atomic_store(&g_sh_live, (int)lroundf((v <= 0 ? 0.0f : v > 1 ? 1.0f : v) * 1000.0f)); }
static int sharp_init(void) {
    VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
                                         {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b};
    if (!vk_check(vk.vkCreateDescriptorSetLayout(vkc.device, &di, NULL, &g_sh_dsl), "DLSS sharpen set layout")) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(sh_push)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_sh_dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (!vk_check(vk.vkCreatePipelineLayout(vkc.device, &li, NULL, &g_sh_pl), "DLSS sharpen pipeline layout")) return 0;
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof dlss_sharpen_spv, .pCode = dlss_sharpen_spv};
    VkShaderModule m;
    if (!vk_check(vk.vkCreateShaderModule(vkc.device, &mi, NULL, &m), "DLSS sharpen shader")) return 0;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
        .layout = g_sh_pl};
    int ok = vk_check(vk.vkCreateComputePipelines(vkc.device, VK_NULL_HANDLE, 1, &ci, NULL, &g_sh_pipe), "DLSS sharpen pipeline");
    vk.vkDestroyShaderModule(vkc.device, m, NULL);
    if (!ok) return 0;
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, SETS}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, SETS}};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = SETS, .poolSizeCount = 2, .pPoolSizes = ps};
    if (!vk_check(vk.vkCreateDescriptorPool(vkc.device, &pi, NULL, &g_sh_pool), "DLSS sharpen pool")) return 0;
    VkDescriptorSetLayout ls[SETS];
    for (int i = 0; i < SETS; i++) ls[i] = g_sh_dsl;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g_sh_pool, .descriptorSetCount = SETS, .pSetLayouts = ls};
    return vk_check(vk.vkAllocateDescriptorSets(vkc.device, &ai, g_sh_sets), "DLSS sharpen sets");
}
/* g_out -> g_sh with RCAS; 1: g_sh holds the picture (GENERAL), 0: use g_out as it is. Under g_mu. */
static int sharpen(VkCommandBuffer cb, float amount);
static int g_dc_i, g_imgs_new;
// flags bit 0: the debug picture; jitter [UIT 0161]: this frame's viewport shift (render pixels, x right, y down);
// [UIT 0465] bits 1..3, gfit, gclear: the game's motion buffer (dlss_mv.comp)
typedef struct { float reproj[16]; int32_t size[2]; int32_t prev_valid, flags; float jitter[2], pad[2]; float gfit[4], gclear[4]; } mv_push;
_Static_assert(sizeof(mv_push) == 128, "dlss_mv.comp push constants (gfit at 96)");

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < vkc.memory.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (vkc.memory.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
static void free_img(own_img *t) {
    if (t->img) vkb_destroy_later(t->view, t->img, t->mem);
    *t = (own_img){0};
}
static int make_img(own_img *t, uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags usage) {
    *t = (own_img){0};
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {w, h, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (!vk_check(vk.vkCreateImage(vkc.device, &ci, NULL, &t->img), "DLSS image")) { t->img = VK_NULL_HANDLE; return 0; }
    VkMemoryRequirements req;
    vk.vkGetImageMemoryRequirements(vkc.device, t->img, &req);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                               .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (ai.memoryTypeIndex == UINT32_MAX || !vk_check(vk.vkAllocateMemory(vkc.device, &ai, NULL, &t->mem), "DLSS memory")) {
        vk.vkDestroyImage(vkc.device, t->img, NULL); *t = (own_img){0}; return 0;
    }
    vk.vkBindImageMemory(vkc.device, t->img, t->mem, 0);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = f, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (!vk_check(vk.vkCreateImageView(vkc.device, &vi, NULL, &t->view), "DLSS view")) {
        vk.vkFreeMemory(vkc.device, t->mem, NULL); vk.vkDestroyImage(vkc.device, t->img, NULL); *t = (own_img){0}; return 0;
    }
    t->fmt = f; t->usage = usage; t->w = w; t->h = h;
    return 1;
}

static int init_objects(void) {
    // 0 and 5 ([UIT 0465] the game's motion buffer, else the depth again) sampled, 1..4 and 6 storage images
    // [UIT 0473] 7, 8: the per-draw motion and its previous depth (else any images of those formats; flag 16 off)
    VkDescriptorSetLayoutBinding b[9];
    for (uint32_t i = 0; i < 9; i++)
        b[i] = (VkDescriptorSetLayoutBinding){i, i == 0 || i == 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 9, .pBindings = b};
    if (!vk_check(vk.vkCreateDescriptorSetLayout(vkc.device, &di, NULL, &g_dsl), "DLSS set layout")) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(mv_push)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (!vk_check(vk.vkCreatePipelineLayout(vkc.device, &li, NULL, &g_pl), "DLSS pipeline layout")) return 0;
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof dlss_mv_spv, .pCode = dlss_mv_spv};
    VkShaderModule m;
    if (!vk_check(vk.vkCreateShaderModule(vkc.device, &mi, NULL, &m), "DLSS shader module")) return 0;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
        .layout = g_pl};
    int ok = vk_check(vk.vkCreateComputePipelines(vkc.device, VK_NULL_HANDLE, 1, &ci, NULL, &g_pipe), "DLSS pipeline");
    vk.vkDestroyShaderModule(vkc.device, m, NULL);
    if (!ok) return 0;
    VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (!vk_check(vk.vkCreateSampler(vkc.device, &si, NULL, &g_samp), "DLSS sampler")) return 0;
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, SETS * 2}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, SETS * 7}};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = SETS, .poolSizeCount = 2, .pPoolSizes = ps};
    if (!vk_check(vk.vkCreateDescriptorPool(vkc.device, &pi, NULL, &g_pool), "DLSS descriptor pool")) return 0;
    VkDescriptorSetLayout ls[SETS];
    for (int i = 0; i < SETS; i++) ls[i] = g_dsl;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g_pool, .descriptorSetCount = SETS, .pSetLayouts = ls};
    return vk_check(vk.vkAllocateDescriptorSets(vkc.device, &ai, g_sets), "DLSS descriptor sets");
}

static int size_images(uint32_t cw, uint32_t ch, uint32_t ow, uint32_t oh) {
    if (g_mv.img && g_mv.w == cw && g_mv.h == ch && g_out.w == ow && g_out.h == oh) return 1;
    free_img(&g_mv); free_img(&g_mask); free_img(&g_dc[0]); free_img(&g_dc[1]); free_img(&g_out); free_img(&g_mvcam);
    const VkImageUsageFlags su = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!make_img(&g_mv, cw, ch, VK_FORMAT_R16G16_SFLOAT, su | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !make_img(&g_mask, cw, ch, VK_FORMAT_R16_SFLOAT, su) ||
        !make_img(&g_dc[0], cw, ch, VK_FORMAT_R32_SFLOAT, su) || !make_img(&g_dc[1], cw, ch, VK_FORMAT_R32_SFLOAT, su) ||
        !make_img(&g_out, ow, oh, VK_FORMAT_R16G16B16A16_SFLOAT, su | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        !make_img(&g_mvcam, mv_check() ? cw : 8, mv_check() ? ch : 8, VK_FORMAT_R16G16_SFLOAT, su)) {
        free_img(&g_mv); free_img(&g_mask); free_img(&g_dc[0]); free_img(&g_dc[1]); free_img(&g_out); free_img(&g_mvcam);
        return 0;
    }
    g_imgs_new = 1;
    DLOG("DLSS images: scene %ux%u, output %ux%u (RGBA16F)", cw, ch, ow, oh);
    return 1;
}

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vk.vkCmdPipelineBarrier2(cb, &d);
}
static void mem_barrier(VkCommandBuffer cb) {   // everything before (this and earlier submissions) -> everything after
    VkMemoryBarrier2 b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vk.vkCmdPipelineBarrier2(cb, &d);
}

static dlss_image as_dl(VkImage img, VkImageView view, VkDeviceMemory mem, VkFormat f, uint32_t w, uint32_t h, VkImageLayout l, VkImageUsageFlags u) {
    return (dlss_image){img, view, mem, f, w, h, l, u};
}
static dlss_image own_dl(const own_img *t) { return as_dl(t->img, t->view, t->mem, t->fmt, t->w, t->h, VK_IMAGE_LAYOUT_GENERAL, t->usage); }

// ---------------------------------------------------------------- [UIT 0464, 0465] the motion check
// Which of the game's render targets hold motion (vkb_mvfit.h)? The draws of a frame from its G-buffer pass to the
// upscale name up to six targets in a format that could (mvc_add_targets, any thread: they ride in the draw state like
// the depth). At the upscale draw, after dlss_mv.comp, dlss_mvstat.comp copies one target's samples next to the camera
// motion into a host-visible buffer (MVC_SLOTS of them, read back MVC_LAG frames later, when the GPU is long done);
// each target is judged over many frames. With TOTK_DLSS_GAME_MV a confirmed target is then merged by dlss_mv.comp.
enum { MVC_SLOTS = 8, MVC_LAG = 6, MVC_SKIP = 32 };
typedef struct {
    VkBuffer buf; VkDeviceMemory mem; void *map; VkDescriptorSet set;
    int busy; uint64_t frame, key; uint32_t seq, fmt, w, h, sw, sh;
} mvc_slot;
static struct {
    int ready;                    // 0 not tried, 1 ready, -1 failed
    VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkPipeline pipe; VkDescriptorPool pool;
    mvc_slot slot[MVC_SLOTS];
    mvf_cand cand[MVF_CANDS];
    uint32_t seq; unsigned rr, samples, frames; uint64_t last_summary;
    uint64_t in_use;              // the key merged last (0: none), for the log
} M;
static _Atomic uint64_t g_skip[MVC_SKIP];   // serials judged "not a motion buffer": not collected again
static atomic_uint g_skip_n;
typedef struct { int32_t size[2], grid[2]; int32_t pair; uint32_t seq; } mvstat_push;

static int mvc_skipped(uint64_t serial) {
    unsigned n = atomic_load_explicit(&g_skip_n, memory_order_relaxed);
    for (unsigned i = 0; i < n && i < MVC_SKIP; i++) if (atomic_load_explicit(&g_skip[i], memory_order_relaxed) == serial) return 1;
    return 0;
}
static void mvc_skip(uint64_t serial) {
    if (mvc_skipped(serial)) return;
    unsigned n = atomic_load(&g_skip_n);
    if (n < MVC_SKIP) { atomic_store(&g_skip[n], serial); atomic_store(&g_skip_n, n + 1); }
}

// any thread: this draw's colour targets that could hold motion (the composed scene and the depth's size class only)
static void mvc_add_targets(vkb_dl_state *st, const p_set_rt *rt) {
    uint32_t sw = st->gdepth.d.width, sh = st->gdepth.d.height;
    for (int i = 0; i < rt->n && i < 8 && st->ncand < (int)(sizeof st->cand / sizeof st->cand[0]); i++) {
        const tex_t *t = rt->color[i];
        if (!t) continue;
        uint32_t f = (uint32_t)t->d.format, w = t->d.width, h = t->d.height;
        if (!mvf_format(f) || w * 2 < sw || h * 2 < sh || w > sw || h > sh) continue;
        if (st->has_comp && t->serial == st->comp.serial) continue;
        int dup = 0;
        for (int j = 0; j < st->ncand; j++) dup |= st->cand[j].serial == t->serial;
        if (dup || mvc_skipped(t->serial)) continue;
        st->cand[st->ncand++] = *t;
    }
}

// a Vulkan image the shaders can sample as floats (no integer formats)
static int mvc_vk_ok(const vkb_image *im) {
    switch (im->format) {
    case VK_FORMAT_R16G16_SFLOAT: case VK_FORMAT_R16G16_SNORM: case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8_SNORM: case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R16G16B16A16_SNORM: case VK_FORMAT_R32G32B32A32_SFLOAT: break;
    default: return 0;
    }
    return (im->usage & VK_IMAGE_USAGE_SAMPLED_BIT) && im->depth <= 1 && !(im->aspect & ~VK_IMAGE_ASPECT_COLOR_BIT);
}

static int mvc_init(void) {
    VkDescriptorSetLayoutBinding b[3] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
                                         {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
                                         {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = b};
    if (!vk_check(vk.vkCreateDescriptorSetLayout(vkc.device, &di, NULL, &M.dsl), "motion check set layout")) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(mvstat_push)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &M.dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (!vk_check(vk.vkCreatePipelineLayout(vkc.device, &li, NULL, &M.pl), "motion check pipeline layout")) return 0;
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof dlss_mvstat_spv, .pCode = dlss_mvstat_spv};
    VkShaderModule m;
    if (!vk_check(vk.vkCreateShaderModule(vkc.device, &mi, NULL, &m), "motion check shader")) return 0;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"}, .layout = M.pl};
    int ok = vk_check(vk.vkCreateComputePipelines(vkc.device, VK_NULL_HANDLE, 1, &ci, NULL, &M.pipe), "motion check pipeline");
    vk.vkDestroyShaderModule(vkc.device, m, NULL);
    if (!ok) return 0;
    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MVC_SLOTS}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, MVC_SLOTS},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, MVC_SLOTS}};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = MVC_SLOTS, .poolSizeCount = 3, .pPoolSizes = ps};
    if (!vk_check(vk.vkCreateDescriptorPool(vkc.device, &pi, NULL, &M.pool), "motion check descriptor pool")) return 0;
    const VkDeviceSize size = 16 + (VkDeviceSize)MVF_N * sizeof(mvf_s);
    for (int i = 0; i < MVC_SLOTS; i++) {
        mvc_slot *sl = &M.slot[i];
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
        if (!vk_check(vk.vkCreateBuffer(vkc.device, &bi, NULL, &sl->buf), "motion check buffer")) return 0;
        VkMemoryRequirements req;
        vk.vkGetBufferMemoryRequirements(vkc.device, sl->buf, &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
            .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        if (ai.memoryTypeIndex == UINT32_MAX || !vk_check(vk.vkAllocateMemory(vkc.device, &ai, NULL, &sl->mem), "motion check memory")) return 0;
        vk.vkBindBufferMemory(vkc.device, sl->buf, sl->mem, 0);
        if (!vk_check(vk.vkMapMemory(vkc.device, sl->mem, 0, size, 0, &sl->map), "motion check map")) return 0;
        VkDescriptorSetAllocateInfo sa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = M.pool, .descriptorSetCount = 1, .pSetLayouts = &M.dsl};
        if (!vk_check(vk.vkAllocateDescriptorSets(vkc.device, &sa, &sl->set), "motion check descriptor set")) return 0;
    }
    return 1;
}

static mvf_cand *mvc_cand(uint64_t key, int add) {
    mvf_cand *c = mvf_find(M.cand, MVF_CANDS, key, add);
    if (c || !add) return c;
    for (int i = 0; i < MVF_CANDS; i++)   // full: a target judged "not motion" makes room
        if (M.cand[i].state == -1) { memset(&M.cand[i], 0, sizeof M.cand[i]); M.cand[i].key = key; return &M.cand[i]; }
    return NULL;
}

// under g_mu: the samples of finished slots
static void mvc_collect(void) {
    if (M.ready != 1) return;
    uint64_t now = vkb_frame();
    for (int i = 0; i < MVC_SLOTS; i++) {
        mvc_slot *sl = &M.slot[i];
        if (!sl->busy || now < sl->frame + MVC_LAG) continue;
        sl->busy = 0;
        if (*(const volatile uint32_t *)sl->map != sl->seq) continue;   // not written (the frame was dropped)
        mvf_fit fit;
        mvf_fit_frame((const mvf_s *)((const char *)sl->map + 16), MVF_N, &fit);
        mvf_cand *c = mvc_cand(sl->key, 1);
        if (!c) continue;
        int fresh = !c->moving && !c->still;
        c->fmt = sl->fmt; c->w = sl->w; c->h = sl->h;
        mvf_add(c, &fit);
        char line[640];
        if (fresh && mv_capture())
            DLOG("motion check: looking at target %s %ux%u (serial %llu, channels %s); scene %ux%u", mvp_fmt_name(c->fmt, line, 16), c->w, c->h,
                 (unsigned long long)(c->key >> 1), (c->key & 1) ? "zw" : "xy", sl->sw, sl->sh);
        if (mvf_judge(c)) {
            mvf_describe(c, sl->sw, sl->sh, line, sizeof line);
            DLOG("motion check: %s%s", line,
                 c->state == 1 ? (game_mv() ? "; used for moving things from now on" : "; Advanced > Developer tools > DLSS internals > Game motion buffer for DLSS would use it")
                 : c->state == -2 ? "; camera motion only again" : "");
            if (c->state == -1) mvc_skip(c->key >> 1);
        } else if (mv_capture() && (c->moving + c->still) % 300 == 0) {
            mvf_describe(c, sl->sw, sl->sh, line, sizeof line);
            DLOG("motion check: %s", line);
        }
    }
    if (mv_capture() && now >= M.last_summary + 3600) {   // about once a minute
        M.last_summary = now;
        int n = 0, yes = 0, no = 0;
        for (int i = 0; i < MVF_CANDS; i++) if (M.cand[i].key) { n++; yes += M.cand[i].state == 1; no += M.cand[i].state < 0; }
        DLOG("motion check: %d targets looked at (%d confirmed, %d not motion or lost, %d undecided), %u samples taken; game motion buffer %s",
             n, yes, no, n - yes - no, M.samples, M.in_use ? "in use" : game_mv() ? "not in use (none confirmed)" : "not used (setting off)");
    }
}

// under g_mu: a confirmed target in this frame's list (TOTK_DLSS_GAME_MV)
static int mvc_pick_use(const vkb_dl_state *st, const vkb_image *color, vkb_image **img, mvf_use *u, int *flags) {
    for (int i = 0; i < st->ncand; i++)
        for (int pair = 0; pair < mvf_pairs((uint32_t)st->cand[i].d.format); pair++) {
            uint64_t key = st->cand[i].serial * 2 + (uint64_t)pair;
            mvf_cand *c = mvc_cand(key, 0);
            if (!c || c->state != 1 || !mvf_use_of(c, u)) continue;
            vkb_image *im = vkb_image_of(&st->cand[i]);
            if (!im || im == color || !mvc_vk_ok(im)) continue;
            *img = im; *flags = 2 | (pair ? 4 : 0) | (u->swap ? 8 : 0);
            if (M.in_use != key) { M.in_use = key; DLOG("game motion buffer in use for moving things (serial %llu, channels %s)", (unsigned long long)(key >> 1), pair ? "zw" : "xy"); }
            return 1;
        }
    if (M.in_use) { M.in_use = 0; DLOG("game motion buffer no longer in use: camera motion only"); }
    return 0;
}

// under g_mu, after dlss_mv.comp: one target's samples into a free slot (every 2nd frame with the capture, else every 4th)
static void mvc_sample(VkCommandBuffer cb, const vkb_dl_state *st, const vkb_image *color, own_img *mv, uint32_t cw, uint32_t ch) {
    if (!st->ncand || vkb_frame() % (mv_capture() ? 2 : 4)) return;
    if (!M.ready) {
        M.ready = mvc_init() ? 1 : -1;
        if (M.ready < 0) DLOG("motion check: could not set up its Vulkan objects (logged above): off for this run");
    }
    if (M.ready != 1) return;
    mvc_slot *sl = NULL;
    for (int i = 0; i < MVC_SLOTS && !sl; i++) if (!M.slot[i].busy) sl = &M.slot[i];
    if (!sl) return;
    // round robin over the targets (and channel pairs) not judged "not motion"
    int total = 0, idx[12], prs[12];
    for (int i = 0; i < st->ncand; i++)
        for (int pair = 0; pair < mvf_pairs((uint32_t)st->cand[i].d.format) && total < 12; pair++) {
            mvf_cand *c = mvc_cand(st->cand[i].serial * 2 + (uint64_t)pair, 0);
            if (c && (c->state == -1 || c->state == -2)) continue;
            idx[total] = i; prs[total] = pair; total++;
        }
    if (!total) return;
    int k = (int)(M.rr++ % (unsigned)total), i = idx[k], pair = prs[k];
    vkb_image *im = vkb_image_of(&st->cand[i]);
    if (!im || im == color || !mvc_vk_ok(im)) { if (im && !mvc_vk_ok(im)) mvc_skip(st->cand[i].serial); return; }
    VkImageView v = vkb_view(im, NULL, 0, VK_IMAGE_VIEW_TYPE_2D);
    if (!v) return;
    vkb_image_use(cb, im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    VkDescriptorImageInfo i0 = {g_samp, v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, i1 = {VK_NULL_HANDLE, mv->view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo b2 = {sl->buf, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[3] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sl->set, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &i0},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sl->set, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &i1},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sl->set, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b2}};
    vk.vkUpdateDescriptorSets(vkc.device, 3, w, 0, NULL);
    mvstat_push p = {{(int32_t)cw, (int32_t)ch}, {MVF_GX, MVF_GY}, pair, ++M.seq};
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.pipe);
    vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, M.pl, 0, 1, &sl->set, 0, NULL);
    vk.vkCmdPushConstants(cb, M.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
    vk.vkCmdDispatch(cb, (MVF_GX + 7) / 8, (MVF_GY + 3) / 4, 1);
    mem_barrier(cb);
    *(volatile uint32_t *)sl->map = 0;
    sl->busy = 1; sl->frame = vkb_frame(); sl->key = st->cand[i].serial * 2 + (uint64_t)pair; sl->seq = M.seq;
    sl->fmt = (uint32_t)st->cand[i].d.format; sl->w = st->cand[i].d.width; sl->h = st->cand[i].d.height; sl->sw = cw; sl->sh = ch;
    M.samples++;
}

// ---------------------------------------------------------------- the upscale draw
// The checks of MacNativeGames' easu_site: one colour target (level 0, layer 0), no blending, a 2D source, a full
// viewport, the constants' output size = the canvas, and a scene no larger than the canvas. 0 when it is the draw, else
// DLR_*. [UIT 0160] images: 0 in the walk (it has none; the sizes come from the textures' descriptors), 1 in the
// recording (the images themselves, *dst_out set).
static int easu_site(const vkb_dl_in *d, int images, vkb_image **dst_out, uint32_t *cw_out, uint32_t *ch_out,
                     uint32_t *ow_out, uint32_t *oh_out) {
    const p_set_rt *rt = d->rt;
    if (rt->n < 1 || !rt->color[0]) return DLR_TARGETS;
    for (int i = 1; i < rt->n && i < 8; i++) if (rt->color[i]) return DLR_TARGETS;
    if (d->blend || d->a2c || (rt->depth && d->ds_test)) return DLR_BLEND;
    const view_t *cv = &rt->cview[0];
    if (rt->has_cview[0] && ((cv->set_levels && cv->base_level) || (cv->set_layers && cv->min_layer))) return DLR_TARGETS;
    uint32_t sw = d->src_w, sh = d->src_h, dw = rt->color[0]->d.width, dh = rt->color[0]->d.height;
    vkb_image *dst = NULL;
    if (images) {
        vkb_image *src = d->src;
        dst = vkb_image_of(rt->color[0]);
        if (!src || !dst || src->depth > 1 || dst->depth > 1 || (src->aspect & ~VK_IMAGE_ASPECT_COLOR_BIT)) return DLR_TEXTURES;
        sw = src->width; sh = src->height; dw = dst->width; dh = dst->height;
    }
    if (!sw || !sh || !dw || !dh) return DLR_TEXTURES;
    if (d->nvp && !(d->vp[0] == 0 && d->vp[1] == 0 && d->vp[2] == (float)dw && d->vp[3] == (float)dh)) return DLR_VIEWPORT;
    if (d->has_sc && !(d->sc.x <= 0 && d->sc.y <= 0 && d->sc.x + d->sc.w >= (int32_t)dw && d->sc.y + d->sc.h >= (int32_t)dh)) return DLR_VIEWPORT;
    float k[20] = {0};
    if (!d->con.addr || d->con.size < sizeof k) return DLR_CONSTANTS;
    vkb_ucap_read(d->con.addr, k, sizeof k);
    uint32_t ow, oh;
    memcpy(&ow, &k[16], 4); memcpy(&oh, &k[17], 4);
    double fw = (double)k[0] * ow, fh = (double)k[1] * oh;
    uint32_t cw = (uint32_t)llround(fw), ch = (uint32_t)llround(fh);
    if (ow != dw || oh != dh || !cw || !ch || cw > sw || ch > sh || fabs(fw - cw) > 0.02 ||
        fabs(fh - ch) > 0.02 || fabsf(k[2] - (0.5f * k[0] - 0.5f)) > 1e-4f || fabsf(k[3] - (0.5f * k[1] - 0.5f)) > 1e-4f) return DLR_CONSTANTS;
    // [UIT 0387] a scene as large as the canvas is DLAA (Streamline's DLAA mode, dlss_sl.c sl_mode): until 0387 it was
    // turned away here, so DLAA at the output size (Scene resolution native) never ran DLSS at all (the 0239 log)
    if (cw > dw || ch > dh) return DLR_TEXTURES;
    *dst_out = dst; *cw_out = cw; *ch_out = ch; *ow_out = dw; *oh_out = dh;
    return 0;
}

// ---------------------------------------------------------------- [UIT 0473] per-draw motion (TOTK_DLSS_DRAW_MV)
// Off by default (Advanced > DLSS internals). With it every game vertex shader is loaded with a store of its final clip
// positions (vkb_spv_pos_store); the walk gives each draw DLSS jitters a slot in the positions buffer and pairs it with
// the same draw in the last frame (vkb_dmv.h); at the upscale draw the paired draws are drawn again from the two
// frames' positions (src/vk/shaders/dmv_redraw.*) into a motion target that dlss_mv.comp prefers to the game's motion
// buffer ([UIT 0465]) and to the camera motion. Positions are stored before the viewport, so the jitter is not in them.
//   TOTK_DLSS_DRAW_MV_BUDGET=<MiB>: the positions buffer (both frames; default 64, 8..1024). A draw past it keeps the
//   camera motion (counted in the 300-frame line of TOTK_DLSS_DEBUG_MV).
#include "vkb_dmv.h"
#include "../vk/dmv_spv.h"
#include "vkb_shader.h"

static atomic_int g_dmv_on = -1;
// [UIT 0576] frame generation needs it: without it Link, whom the camera follows, gets the ground's motion and is smeared
static int dmv_env(void) { const char *e = getenv("TOTK_DLSS_DRAW_MV"); return e && *e ? atoi(e) == 1 : vk_fg_on(); }
int vkb_dmv_on(void) {
    int v = atomic_load(&g_dmv_on);
    if (v >= 0) return v;
    int want = dmv_env(), ok = want && vkc.has_pos_store && dlss_available();
    int expect = -1;
    if (atomic_compare_exchange_strong(&g_dmv_on, &expect, ok) && want)
        DLOG("[UIT 0473] %s: %s", env_int("TOTK_DLSS_DRAW_MV", 0) == 1 ? "TOTK_DLSS_DRAW_MV=1" : "frame generation", ok ? "motion vectors of each draw on (vertex shaders store their positions)"
             : !dlss_available() ? "off: DLSS is not available" : "off: the GPU lacks bufferDeviceAddress or vertexPipelineStoresAndAtomics");
    return atomic_load(&g_dmv_on);
}
static const VkPushConstantRange k_dmv_range = {VK_SHADER_STAGE_VERTEX_BIT, 0, 32};
const VkPushConstantRange *vkb_dmv_push_range(void) { return vkb_dmv_on() ? &k_dmv_range : NULL; }

enum { DMV_PD = 16384 };
typedef struct { _Atomic(const uint8_t *) a; _Atomic uint32_t stamp; uint32_t pc[8]; } dmv_pd;   // payload -> push
typedef struct { vkb_dmv_draw d; uint32_t off, prev, span, vlo, ilo, ninst, stamp; } dmv_rd;    // a draw to draw again
typedef struct { uint32_t cur[2], prev[2], r[4], s[4]; float v[4], d[4]; } dmv_rpush;   // dmv_redraw.vert
_Static_assert(sizeof(dmv_rpush) == 80, "dmv_redraw push constants");
static struct {
    pthread_mutex_t mu;
    dmv_state *s;                        // the walk's (one thread)
    dmv_ixr ixr[DMV_IXR];                // [UIT 0576]
    VkBuffer buf; VkDeviceMemory mem; VkDeviceAddress addr; uint64_t bytes;
    int tried;                           // the buffer: 0 not tried, 1 made, -1 failed (the walk)
    atomic_int made;                     // the buffer is there (the recording reads this)
    atomic_int zeroed;                   // the recording cleared it (headers 0): the walk may hand out slots
    dmv_pd pd[2][DMV_PD];                // [stamp & 1]
    dmv_rd rd[2][DMV_MAX_DRAWS]; uint32_t nrd[2];
    // the redraw (recording, under g_mu)
    int ready; VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkPipeline pipe; VkDescriptorPool pool; VkDescriptorSet sets[SETS]; unsigned set_i;
    own_img mv, pd_img; int imgs_new;
    // statistics (TOTK_DLSS_DEBUG_MV, every 300 frames)
    unsigned frames; uint64_t redrawn, no_index;
} D = {.mu = PTHREAD_MUTEX_INITIALIZER};

static uint32_t pd_hash(const uint8_t *a) { uint64_t h = dmv_mix(7, (uint64_t)(uintptr_t)a); return (uint32_t)h & (DMV_PD - 1); }

static int dmv_buffer(void) {   // the walk: the positions buffer, made once (cleared by the next recording of the upscale)
    if (D.tried) return D.tried > 0;
    D.tried = -1;
    int mib = env_int("TOTK_DLSS_DRAW_MV_BUDGET", 64);
    if (mib < 8) mib = 8;
    if (mib > 1024) mib = 1024;
    D.bytes = (uint64_t)mib << 20;
    D.s = calloc(1, sizeof *D.s);
    if (!D.s) return 0;
    dmv_init(D.s, (uint32_t)(D.bytes / 32));   // vec4 per half
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = D.bytes,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    if (!vk_check(vk.vkCreateBuffer(vkc.device, &bi, NULL, &D.buf), "per-draw motion buffer")) { D.buf = VK_NULL_HANDLE; return 0; }
    VkMemoryRequirements req;
    vk.vkGetBufferMemoryRequirements(vkc.device, D.buf, &req);
    VkMemoryAllocateFlagsInfo fi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &fi, .allocationSize = req.size,
                               .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (ai.memoryTypeIndex == UINT32_MAX || !vk_check(vk.vkAllocateMemory(vkc.device, &ai, NULL, &D.mem), "per-draw motion memory")) {
        vk.vkDestroyBuffer(vkc.device, D.buf, NULL); D.buf = VK_NULL_HANDLE; return 0;
    }
    vk.vkBindBufferMemory(vkc.device, D.buf, D.mem, 0);
    VkBufferDeviceAddressInfo dai = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = D.buf};
    D.addr = vk.vkGetBufferDeviceAddress(vkc.device, &dai);
    if (!D.addr) return 0;
    uint64_t given, left;
    vkb_shader_pos_store_stats(&given, &left);
    DLOG("[UIT 0473] per-draw motion: positions buffer %d MiB (%u vertices a frame); vertex shaders with the store so far %llu, "
         "without %llu", mib, D.s->cap, (unsigned long long)given, (unsigned long long)left);
    D.tried = 1;
    atomic_store(&D.made, 1);
    return 1;
}

// the walk, at the first G-buffer draw of a frame: a new stamp when this frame is jittered (0: no per-draw motion)
static uint32_t dmv_walk_frame(int jittered) {
    if (!vkb_dmv_on()) return 0;
    if (!jittered || !dmv_buffer() || !atomic_load(&D.zeroed)) { if (D.s) dmv_forget(D.s); return 0; }
    dmv_frame_begin(D.s);
    D.nrd[D.s->stamp & 1] = 0;
    if (debug_mv() && ++D.frames >= 300) {
        dmv_state *s = D.s;
        DLOG("[debug-mv] per-draw motion, %u frames: %llu candidate draws, %llu not moving, %llu with a slot (pairs: key 1 %llu, key 2 %llu, none %llu), "
             "no slot: budget %llu, unbounded %llu, too many %llu; %.0f vertices a frame; drawn again %llu, index buffer not found %llu",
             D.frames, (unsigned long long)s->n_cand, (unsigned long long)s->n_still, (unsigned long long)s->n_slot, (unsigned long long)s->n_k1, (unsigned long long)s->n_k2,
             (unsigned long long)s->n_none, (unsigned long long)s->n_budget, (unsigned long long)s->n_span, (unsigned long long)s->n_draws_full,
             (double)s->verts / D.frames, (unsigned long long)D.redrawn, (unsigned long long)D.no_index);
        s->n_still = s->n_cand = s->n_slot = s->n_k1 = s->n_k2 = s->n_none = s->n_budget = s->n_span = s->n_draws_full = s->verts = 0;
        D.frames = 0; D.redrawn = D.no_index = 0;
    }
    return D.s->stamp;
}

void vkb_dmv_walk(const vkb_dl_state *st, const uint8_t *a, const vkb_dmv_draw *d) {
    if (!st->dmv_stamp || !D.s || st->dmv_stamp != D.s->stamp) return;
    dmv_in in = {.vs = d->vs, .fs = d->fs, .ibuf = d->ibuf, .vbuf0 = d->vbuf0, .count = d->count, .itype = d->itype,
                 .first = d->first, .base_instance = d->base_instance, .ninst = d->ninst, .vb_elems = d->vb_elems, .sig = d->sig};
    dmv_out o;
    if (!dmv_wants(D.s, &in)) return;   // [UIT 0576] it does not move: the camera's motion is right for it
    if (in.itype < 3) {
        VkBuffer b; VkDeviceSize off;   // (guest addresses are host addresses; only memory the game gave the GPU is read)
        const void *ix = vkb_gpu_addr(in.ibuf, (uint64_t)in.count << in.itype, &b, &off) ? (const void *)(uintptr_t)in.ibuf : NULL;
        in.ranged = (uint32_t)dmv_ix_range(D.ixr, ix, in.ibuf, in.count, in.itype, d->restart, D.s->stamp, &in.imin, &in.imax);
    }
    if (!dmv_assign(D.s, &in, &o)) return;
    uint32_t par = D.s->stamp & 1;
    uint64_t ad = D.addr + (uint64_t)o.off * 16;
    dmv_pd *t = D.pd[par];
    for (uint32_t i = pd_hash(a), n = 0; n < 64; i = (i + 1) & (DMV_PD - 1), n++) {
        if (atomic_load_explicit(&t[i].stamp, memory_order_relaxed) == D.s->stamp && atomic_load_explicit(&t[i].a, memory_order_relaxed) != a) continue;
        atomic_store_explicit(&t[i].stamp, 0, memory_order_relaxed);   // (a reader sees no entry while it is written)
        uint32_t pc[8] = {(uint32_t)ad, (uint32_t)(ad >> 32), o.span, o.vlo, o.ilo, o.ninst, o.stamp, 0};
        memcpy(t[i].pc, pc, sizeof pc);
        atomic_store_explicit(&t[i].a, a, memory_order_relaxed);
        atomic_store_explicit(&t[i].stamp, D.s->stamp, memory_order_release);
        break;
    }
    if (o.prev != DMV_NONE && D.nrd[par] < DMV_MAX_DRAWS)
        D.rd[par][D.nrd[par]++] = (dmv_rd){*d, o.off, o.prev, o.span, o.vlo, o.ilo, o.ninst, o.stamp};
}

// the recording: what a draw pushes (every graphics draw while the setting is on; zeros: no store)
void vkb_dmv_push(const vkb_dl_state *st, const uint8_t *a, uint32_t pc[8]) {
    memset(pc, 0, 32);
    uint32_t stamp = st->dmv_stamp;
    if (!stamp || !D.addr) return;
    dmv_pd *t = D.pd[stamp & 1];
    for (uint32_t i = pd_hash(a), n = 0; n < 64; i = (i + 1) & (DMV_PD - 1), n++) {
        if (atomic_load_explicit(&t[i].stamp, memory_order_acquire) != stamp) return;
        if (atomic_load_explicit(&t[i].a, memory_order_relaxed) != a) continue;
        uint32_t c[8];
        memcpy(c, t[i].pc, sizeof c);
        if (atomic_load_explicit(&t[i].stamp, memory_order_acquire) != stamp) return;
        // whatever happened, never a store outside the buffer
        uint64_t ad = (uint64_t)c[0] | (uint64_t)c[1] << 32, need = 16 * (1 + (uint64_t)c[2] * c[5]);
        if (ad < D.addr || ad + need > D.addr + D.bytes || c[6] != stamp) return;
        memcpy(pc, c, sizeof c);
        return;
    }
}

static int dmv_objects(void) {   // under g_mu
    if (D.ready) return D.ready > 0;
    D.ready = -1;
    VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b};
    if (!vk_check(vk.vkCreateDescriptorSetLayout(vkc.device, &di, NULL, &D.dsl), "per-draw motion set layout")) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(dmv_rpush)};
    VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &D.dsl,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (!vk_check(vk.vkCreatePipelineLayout(vkc.device, &li, NULL, &D.pl), "per-draw motion layout")) return 0;
    VkShaderModuleCreateInfo mv = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof dmv_redraw_vert_spv, .pCode = dmv_redraw_vert_spv};
    VkShaderModuleCreateInfo mf = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof dmv_redraw_frag_spv, .pCode = dmv_redraw_frag_spv};
    VkShaderModule m[2] = {0};
    if (!vk_check(vk.vkCreateShaderModule(vkc.device, &mv, NULL, &m[0]), "per-draw motion shader") ||
        !vk_check(vk.vkCreateShaderModule(vkc.device, &mf, NULL, &m[1]), "per-draw motion shader")) {
        if (m[0]) vk.vkDestroyShaderModule(vkc.device, m[0], NULL);
        return 0;
    }
    VkPipelineShaderStageCreateInfo stg[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = m[0], .pName = "main"},
                                              {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = m[1], .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vis = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ias = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    // the scene's depth read-only: what is hidden is not shaded (the fragment shader then keeps only the visible surface)
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = 1, .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL};
    VkPipelineColorBlendAttachmentState cba[2] = {{.colorWriteMask = 3}, {.colorWriteMask = 1}};
    VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 2, .pAttachments = cba};
    VkDynamicState dyn[4] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE};
    VkPipelineDynamicStateCreateInfo dys = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 4, .pDynamicStates = dyn};
    VkFormat cf[2] = {VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R32_SFLOAT};
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 2, .pColorAttachmentFormats = cf,
                                        .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT};
    VkGraphicsPipelineCreateInfo gi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, .stageCount = 2, .pStages = stg, .pVertexInputState = &vis,
        .pInputAssemblyState = &ias, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds,
        .pColorBlendState = &cbs, .pDynamicState = &dys, .layout = D.pl};
    int ok = vk_check(vk.vkCreateGraphicsPipelines(vkc.device, VK_NULL_HANDLE, 1, &gi, NULL, &D.pipe), "per-draw motion pipeline");
    vk.vkDestroyShaderModule(vkc.device, m[0], NULL); vk.vkDestroyShaderModule(vkc.device, m[1], NULL);
    if (!ok) return 0;
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, SETS};
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = SETS, .poolSizeCount = 1, .pPoolSizes = &ps};
    if (!vk_check(vk.vkCreateDescriptorPool(vkc.device, &pi, NULL, &D.pool), "per-draw motion pool")) return 0;
    VkDescriptorSetLayout ls[SETS];
    for (int i = 0; i < SETS; i++) ls[i] = D.dsl;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = D.pool, .descriptorSetCount = SETS, .pSetLayouts = ls};
    if (!vk_check(vk.vkAllocateDescriptorSets(vkc.device, &ai, D.sets), "per-draw motion sets")) return 0;
    D.ready = 1;
    return 1;
}
static int dmv_images(uint32_t cw, uint32_t ch) {
    if (D.mv.img && D.mv.w == cw && D.mv.h == ch) return 1;
    free_img(&D.mv); free_img(&D.pd_img);
    const VkImageUsageFlags u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (!make_img(&D.mv, cw, ch, VK_FORMAT_R16G16_SFLOAT, u) || !make_img(&D.pd_img, cw, ch, VK_FORMAT_R32_SFLOAT, u)) {
        free_img(&D.mv); free_img(&D.pd_img);
        return 0;
    }
    D.imgs_new = 1;
    return 1;
}

// the recording of the upscale draw, under g_mu, the scene's depth in DEPTH_READ_ONLY_OPTIMAL: the paired draws of
// this frame drawn again into D.mv / D.pd_img. Returns 1 when the targets hold this frame's per-draw motion.
static int dmv_redraw(VkCommandBuffer cb, uint32_t stamp, uint32_t n, vkb_image *depth, uint32_t cw, uint32_t ch) {
    if (!stamp || !D.addr || !dmv_objects() || !dmv_images(cw, ch)) return 0;
    VkImageView sv = vkb_view(depth, NULL, 0, VK_IMAGE_VIEW_TYPE_2D), av = vkb_view(depth, NULL, 1, VK_IMAGE_VIEW_TYPE_2D);
    if (!sv || !av) return 0;
    if (D.imgs_new) { img_barrier(cb, D.mv.img, VK_IMAGE_LAYOUT_UNDEFINED); img_barrier(cb, D.pd_img.img, VK_IMAGE_LAYOUT_UNDEFINED); D.imgs_new = 0; }
    VkDescriptorSet set = D.sets[D.set_i++ % SETS];
    VkDescriptorImageInfo ii = {g_samp, sv, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    vk.vkUpdateDescriptorSets(vkc.device, 1, &w, 0, NULL);
    VkRenderingAttachmentInfo ra[2] = {{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = D.mv.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE},
                                       {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = D.pd_img.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue.color.float32 = {-1, 0, 0, 0}}};
    VkRenderingAttachmentInfo rda = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = av, .imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                                     .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_NONE};
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {cw, ch}}, .layerCount = 1, .colorAttachmentCount = 2,
                          .pColorAttachments = ra, .pDepthAttachment = &rda};
    vk.vkCmdBeginRendering(cb, &ri);
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, D.pipe);
    vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, D.pl, 0, 1, &set, 0, NULL);
    VkRect2D sc = {{0, 0}, {cw, ch}};
    vk.vkCmdSetScissor(cb, 0, 1, &sc);
    const dmv_rd *rd = D.rd[stamp & 1];
    if (n > DMV_MAX_DRAWS) n = DMV_MAX_DRAWS;
    uint32_t drawn = 0;
    for (uint32_t i = 0; i < n; i++) {
        const dmv_rd *r = &rd[i];
        if (r->stamp != stamp) continue;
        const vkb_dmv_draw *d = &r->d;
        if (d->itype < 3) {   // the index buffer as the draw found it (this submission's copy, else the game's memory)
            uint32_t isz = d->itype == 0 ? 1 : d->itype == 1 ? 2 : 4;
            VkBuffer ib; VkDeviceSize io;
            if (!d->ibuf || !(vkb_ucap_range(d->ibuf, (uint64_t)d->count * isz, &ib, &io) || vkb_gpu_addr(d->ibuf, (uint64_t)d->count * isz, &ib, &io))) { D.no_index++; continue; }
            vk.vkCmdBindIndexBuffer(cb, ib, io, d->itype == 0 ? VK_INDEX_TYPE_UINT8_EXT : d->itype == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        }
        VkViewport vp = {d->vp[0], d->vp[1], d->vp[2], d->vp[3], d->vp[4], d->vp[5]};
        vk.vkCmdSetViewport(cb, 0, 1, &vp);
        vk.vkCmdSetPrimitiveTopology(cb, (VkPrimitiveTopology)d->topo);
        vk.vkCmdSetPrimitiveRestartEnable(cb, d->restart ? VK_TRUE : VK_FALSE);
        uint64_t ca = D.addr + (uint64_t)r->off * 16, pa = D.addr + (uint64_t)r->prev * 16;
        dmv_rpush p = {{(uint32_t)ca, (uint32_t)(ca >> 32)}, {(uint32_t)pa, (uint32_t)(pa >> 32)}, {r->span, r->vlo, r->ilo, r->ninst}, {stamp, 0, 0, 0},
                       {d->vp[2], d->vp[3], 4e-6f, 96}, {d->vp[4], d->vp[5], 0, 0}};
        vk.vkCmdPushConstants(cb, D.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        if (d->itype < 3) vk.vkCmdDrawIndexed(cb, d->count, r->ninst, 0, d->first, d->base_instance);
        else vk.vkCmdDraw(cb, d->count, r->ninst, (uint32_t)d->first, d->base_instance);
        drawn++;
    }
    vk.vkCmdEndRendering(cb);
    vkb_rec_invalidate();   // our own pipeline and dynamic state
    D.redrawn += drawn;
    return 1;
}

/* [UIT 0485] The jittered scene after DLSS. totk-pc-recomp hands DLSS's picture to any later pass that samples the
   scene, for its case where the game's tonemap (not the upscale draw) did the scaling and the jittered scene reached
   the screen. Here jitter only runs while the walk confirms the game's own upscale draw is the one DLSS replaces, so
   that case keeps the game's upscale and no jitter. What is left is a draw after the upscale (same frame) still
   sampling the scene: counted and logged, so a log shows whether any such draw exists before swapping images. */
static vkb_image *_Atomic g_scene_after;   /* the scene DLSS read this frame, until the next frame's G-buffer */
void vkb_dl_sampled(const vkb_image *im) {
    vkb_image *s = atomic_load_explicit(&g_scene_after, memory_order_relaxed);
    if (!s || im != s) return;
    if (atomic_fetch_add(&g_scene_reads, 1) == 0)
        DLOG("a draw after DLSS samples the jittered scene (%ux%u): that draw shows it without DLSS (counted in the status line)",
             im->width, im->height);
}

static int sharpen(VkCommandBuffer cb, float amount) {
    if (amount <= 0) return 0;
    if (!g_sh_ready) {
        g_sh_ready = sharp_init() ? 1 : -1;
        if (g_sh_ready < 0) DLOG("sharpening after DLSS could not be set up: DLSS's picture goes out as it is");
    }
    if (g_sh_ready < 0) return 0;
    if (!g_sh.img || g_sh.w != g_out.w || g_sh.h != g_out.h) {
        free_img(&g_sh);
        if (!make_img(&g_sh, g_out.w, g_out.h, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
            g_sh_ready = -1;
            DLOG("sharpening after DLSS: no image for it: DLSS's picture goes out as it is");
            return 0;
        }
        img_barrier(cb, g_sh.img, VK_IMAGE_LAYOUT_UNDEFINED);
        DLOG("sharpening after DLSS: %.2f (TOTK_DLSS_SHARPNESS)", amount);
    }
    VkDescriptorSet set = g_sh_sets[g_sh_i++ % SETS];
    VkDescriptorImageInfo ii[2] = {{g_samp, g_out.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, g_sh.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2];
    for (uint32_t i = 0; i < 2; i++)
        w[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = i, .descriptorCount = 1,
            .descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii[i]};
    vk.vkUpdateDescriptorSets(vkc.device, 2, w, 0, NULL);
    sh_push p = {{amount, 0, 0, 0}, {(int32_t)g_out.w, (int32_t)g_out.h}};
    mem_barrier(cb);
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_sh_pipe);
    vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_sh_pl, 0, 1, &set, 0, NULL);
    vk.vkCmdPushConstants(cb, g_sh_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
    vk.vkCmdDispatch(cb, (g_out.w + 7) / 8, (g_out.h + 7) / 8, 1);
    vkb_rec_invalidate();
    return 1;
}

static int record_dlss(vkb_dl_state *st, const vkb_dl_in *d, const ring_e *e, vkb_image *dst, uint32_t cw, uint32_t ch) {
    vkb_image *depth = st->has_gdepth ? vkb_image_of(&st->gdepth) : NULL;
    if (!depth || depth->width < cw || depth->height < ch || depth->format != VK_FORMAT_D32_SFLOAT) return 0;
    vkb_image *color = d->src;
    if (st->has_comp) {   // the composed scene before FXAA, when it is the same picture
        vkb_image *c = vkb_image_of(&st->comp);
        if (c && c->width == color->width && c->height == color->height && c->format == color->format) color = c;
    }
    pthread_mutex_lock(&g_mu);
    if (!g_ready) g_ready = init_objects() ? 1 : -1;
    int ok = g_ready == 1 && size_images(cw, ch, dst->width, dst->height);
    if (!ok) { pthread_mutex_unlock(&g_mu); return 0; }
    VkCommandBuffer cb = vkb_cmd();
    VkImageView dview = vkb_view(depth, NULL, 0, VK_IMAGE_VIEW_TYPE_2D), cview = vkb_view(color, NULL, 0, VK_IMAGE_VIEW_TYPE_2D);
    if (!dview || !cview) { pthread_mutex_unlock(&g_mu); return 0; }
    vkb_pass_end_r(PE_OTHER);
    int dt = dt_begin(cb);   // [UIT 0475]
    // [UIT 0473] the per-draw motion: the positions buffer cleared once (the walk hands out slots from the next frame on),
    // then each frame the paired draws drawn again on the scene's depth
    int dmv = 0;
    if (vkb_dmv_on() && atomic_load(&D.made)) {
        if (!atomic_load(&D.zeroed)) {
            vk.vkCmdFillBuffer(cb, D.buf, 0, VK_WHOLE_SIZE, 0);
            mem_barrier(cb);
            atomic_store(&D.zeroed, 1);
        } else if (e->dmv_stamp && e->dmv_n) {
            vkb_image_use(cb, depth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
            mem_barrier(cb);   // the positions the vertex shaders stored
            dmv = dmv_redraw(cb, e->dmv_stamp, e->dmv_n, depth, cw, ch);
            mem_barrier(cb);
        }
    }
    vkb_image_use(cb, depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    vkb_image_use(cb, color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    if (g_imgs_new) {
        own_img *all[] = {&g_mv, &g_mask, &g_dc[0], &g_dc[1], &g_out, &g_mvcam};
        for (unsigned i = 0; i < 6; i++) img_barrier(cb, all[i]->img, VK_IMAGE_LAYOUT_UNDEFINED);
        g_imgs_new = 0;
    } else mem_barrier(cb);
    // [UIT 0464, 0465] the motion check: last frames' samples first; then this frame's confirmed game motion buffer
    vkb_image *gimg = NULL; VkImageView gview = dview; mvf_use gu; int gflags = 0;
    if (mv_check()) {
        mvc_collect();
        if (game_mv() && mvc_pick_use(st, color, &gimg, &gu, &gflags)) {
            vkb_image_use(cb, gimg, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT);
            gview = vkb_view(gimg, NULL, 0, VK_IMAGE_VIEW_TYPE_2D);
            if (!gview) { gview = dview; gimg = NULL; gflags = 0; }
        }
    }
    // motion vectors, this frame's depth copy and the reactive hint
    VkDescriptorSet set = g_sets[g_set_i++ % SETS];
    own_img *prev = &g_dc[g_dc_i ^ 1], *cur = &g_dc[g_dc_i];
    g_dc_i ^= 1;
    VkDescriptorImageInfo ii[9] = {{g_samp, dview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, {VK_NULL_HANDLE, prev->view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, g_mv.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, cur->view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, g_mask.view, VK_IMAGE_LAYOUT_GENERAL}, {g_samp, gview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {VK_NULL_HANDLE, g_mvcam.view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, dmv ? D.mv.view : g_mvcam.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, dmv ? D.pd_img.view : prev->view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[9];
    for (uint32_t i = 0; i < 9; i++)
        w[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = i, .descriptorCount = 1,
            .descriptorType = i == 0 || i == 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii[i]};
    vk.vkUpdateDescriptorSets(vkc.device, 9, w, 0, NULL);
    mv_push p = {.size = {(int32_t)cw, (int32_t)ch}, .prev_valid = !e->reset, .jitter = {e->ejx, e->ejy}};
    for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) p.reproj[c * 4 + r] = e->reproj[r * 4 + c];   // GLSL mat4: column major
    if (gimg && g_mvcam.w == cw && g_mvcam.h == ch) {   // [UIT 0465]
        p.flags = gflags;
        p.gfit[0] = gu.a0; p.gfit[1] = gu.b0; p.gfit[2] = gu.a1; p.gfit[3] = gu.b1;
        p.gclear[0] = gu.clear_x; p.gclear[1] = gu.clear_y; p.gclear[2] = gu.has_clear ? 1.0f : 0.0f; p.gclear[3] = MVF_MERGE_PX;
    }
    if (dmv) p.flags |= 16;   // [UIT 0473] the per-draw motion first, then the game's (0465), then the camera's
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipe);
    vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_pl, 0, 1, &set, 0, NULL);
    vk.vkCmdPushConstants(cb, g_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
    vk.vkCmdDispatch(cb, (cw + 7) / 8, (ch + 7) / 8, 1);
    mem_barrier(cb);
    if (mv_check() && !e->reset) mvc_sample(cb, st, color, p.flags & 2 ? &g_mvcam : &g_mv, cw, ch);   // [UIT 0464]
    // DLSS
    dlss_frame f = {0};
    f.cb = cb; f.frame = (uint32_t)vkb_frame();
    f.color = as_dl(color->img, cview, color->mem, color->format, color->width, color->height, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, color->usage);
    f.depth = as_dl(depth->img, dview, depth->mem, depth->format, depth->width, depth->height, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depth->usage);
    f.motion = own_dl(&g_mv); f.bias = own_dl(&g_mask); f.output = own_dl(&g_out);
    f.in_w = cw; f.in_h = ch;
    dlm_jitter_report(e->ejx, e->ejy, jitter_sign(), &f.jitter_x, &f.jitter_y);   // [UIT 0161] see vkb_dlss_math.h
    f.reset = e->reset;
    // [UIT 0492] HDR10: after the replaced tonemap the colours go above 1.0 at the game's FSR point too, so DLSS
    // (colorBuffersHDR) and FSR 3.1 (HIGH_DYNAMIC_RANGE) are told so
    f.hdr = d->easu == 2 || vkb_hdr_on();
    memcpy(f.clip_to_prev, e->reproj, sizeof f.clip_to_prev);
    memcpy(f.prev_to_clip, e->inv, sizeof f.prev_to_clip);
    f.near_z = e->nz; f.far_z = e->fz; f.fov_y = e->fov;
    if (dlss_engine_fsr3()) {   // [UIT 0487] FSR 3.1: the same inputs; every image in GENERAL, as the SDK's backend wants
        vkb_image_use(cb, color, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        vkb_image_use(cb, depth, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        mem_barrier(cb);
        static uint64_t last_ns;
        uint64_t now = runtime_now_ns();
        Fsr3Frame q = {color->img, color->format, depth->img, g_mv.img, g_out.img, cw, ch, g_out.w, g_out.h,
                       f.jitter_x, f.jitter_y, e->nz, e->fz, e->fov, last_ns ? (float)((now - last_ns) / 1e6) : 16.7f,
                       e->reset, d->easu == 2, 0.0f};
        last_ns = now;
        ok = fsr3_dispatch(cb, &q);
        if (!ok && fsr3_failed()) dlss_note_failure_final();
        mem_barrier(cb);
    } else
    ok = dlss_evaluate(&f);
    vkb_rec_invalidate();   // Streamline bound its own pipeline and descriptors
    if (ok && debug_mv() >= 2) {   // the motion vectors as a picture in place of the DLSS output
        mem_barrier(cb);
        p.flags = 1 | (p.flags & 30);   // the picture shows the motion DLSS got ([UIT 0465] with the game's, when merging)
        vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipe);
        vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_pl, 0, 1, &set, 0, NULL);
        vk.vkCmdPushConstants(cb, g_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
        vk.vkCmdDispatch(cb, (cw + 7) / 8, (ch + 7) / 8, 1);
        mem_barrier(cb);
        VkImageBlit vr = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)cw, (int32_t)ch, 1}},
                          {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)g_out.w, (int32_t)g_out.h, 1}}};
        vk.vkCmdBlitImage(cb, g_mv.img, VK_IMAGE_LAYOUT_GENERAL, g_out.img, VK_IMAGE_LAYOUT_GENERAL, 1, &vr, VK_FILTER_NEAREST);
        vkb_rec_invalidate();
    }
    if (ok) {
        int sh = debug_mv() < 2 && sharpen(cb, sharp_amount());   // [UIT 0483]
        mem_barrier(cb);
        vkb_image_use(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageBlit r = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)g_out.w, (int32_t)g_out.h, 1}},
                         {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)dst->width, (int32_t)dst->height, 1}}};
        vk.vkCmdBlitImage(cb, sh ? g_sh.img : g_out.img, VK_IMAGE_LAYOUT_GENERAL, dst->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r, VK_FILTER_NEAREST);
        vkb_image_written_by(dst, VKB_W_UPSCALE, 0);
        if (vk_fg_on() && debug_mv() < 2) {   // [UIT 0574] frame generation: this scene's depth and motion, and the picture before the HUD
            vkb_image_use(cb, depth, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_READ_BIT);
            vkb_image_use(cb, dst, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                          VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
            mem_barrier(cb);
            FgScene s = {depth->img, g_mv.img, cw, ch, dst->width, dst->height, f.jitter_x, f.jitter_y, e->nz, e->fz, e->fov, e->reset};
            VkImageView dv = vkb_view(dst, NULL, 0, VK_IMAGE_VIEW_TYPE_2D);
            if (dv && vk_fg_scene(cb, &s)) vk_fg_hudless(cb, dst->img, dv, dst->format, dst->width, dst->height);
            mem_barrier(cb);
            vkb_rec_invalidate();
        }
    }
    if (ok) atomic_store(&g_scene_after, color);   // [UIT 0485]
    dt_end(cb, dt);   // [UIT 0475]
    pthread_mutex_unlock(&g_mu);
    static atomic_uint said;
    if (ok && atomic_fetch_add(&said, 1) == 0)
        DLOG("DLSS replaces the game's upscale: scene %ux%u -> canvas %ux%u, %s, colour from %s", cw, ch, dst->width, dst->height,
             d->easu == 2 ? "HDR" : "display colour", color == d->src ? "the upscale's source" : "the composed scene (before FXAA)");
    return ok;
}

// ---------------------------------------------------------------- per draw
int vkb_dl_draw(vkb_dl_state *st, const vkb_dl_in *d) {
    const p_set_rt *rt = d->rt;
    int walk = d->role != 0, rec = d->role != 1;
    if (walk && mv_probe()) probe_draw(st, d);
    // the composed scene
    if (d->fs_key && !strncmp(d->fs_key, K_COMPOSE, 16) && rt->n >= 1 && rt->color[0]) { st->comp = *rt->color[0]; st->has_comp = 1; }
    // the first G-buffer draw of a frame
    if (!st->gb_seen && rt->depth && rt->n >= 3 && rt->depth->d.format == NVN_FMT_D32F && rt->color[0] &&
        rt->depth->d.width == rt->color[0]->d.width && rt->depth->d.height == rt->color[0]->d.height && rt->depth->d.width >= 320) {
        int nc = 0;
        for (int i = 0; i < rt->n && i < 8; i++) nc += rt->color[i] != NULL;
        if (nc >= 3) {
            st->gb_seen = 1; st->gdepth = *rt->depth; st->has_gdepth = 1;
            if (rec) atomic_store(&g_scene_after, NULL);   // [UIT 0485] a new frame's scene
            ring_e e = {0};
            if (walk) { walk_gb(d, &e); e.a = d->a; e.gen = W.gen; if (d->role == 1) ring_put(&e); }
            else if (!ring_take(d->a, R_GB, &e)) e.jit_on = 0;
            st->jit_on = e.jit_on; st->jx = e.jx; st->jy = e.jy; st->dmv_stamp = e.jit_on ? e.dmv_stamp : 0;
        }
    }
    if (st->gb_seen && !d->easu && mv_check()) mvc_add_targets(st, rt);   // [UIT 0464]
    if (!d->easu) return 0;
    // the upscale draw: the frame's scene is over
    vkb_image *dst = NULL;
    uint32_t cw = 0, ch = 0, ow = 0, oh = 0;
    int why = st->has_gdepth ? easu_site(d, rec, &dst, &cw, &ch, &ow, &oh) : DLR_NO_DEPTH;
    ring_e e = {0};
    if (walk) {
        if (!why) walk_easu(cw, ch, ow, oh, &e);
        else { W.prev_ok = 0; W.easu_live = 0; e.why = why; }
        e.a = d->a; e.gen = W.gen; e.kind = R_EASU;
        if (st->dmv_stamp && D.s && st->dmv_stamp == D.s->stamp) { e.dmv_stamp = st->dmv_stamp; e.dmv_n = D.nrd[st->dmv_stamp & 1]; }   // [UIT 0473]
        if (d->role == 1) ring_put(&e);
        status_line();
    } else if (!ring_take(d->a, R_EASU, &e)) { e.ok = 0; e.why = DLR_UNPAIRED; }
    st->gb_seen = 0; st->jit_on = 0; st->ncand = 0; st->dmv_stamp = 0;
    if (!rec) return 0;
    int reason = why ? why : !e.ok ? (e.why ? e.why : DLR_UNPAIRED) : !dlss_active() ? DLR_OFF : 0;
    // the walk accepted what the recording cannot do (or the two lost each other): the frame was jittered for nothing, so
    // the walk resets the history and waits
    if ((why && e.ok) || (reason == DLR_UNPAIRED && dlss_active())) atomic_store(&g_rec_bad, 1);
    if (reason) {
        if (reason < DLR_N) {
            if (atomic_fetch_add(&g_kept[reason], 1) == 0)
                DLOG("the game's upscale draw kept (%s)%s", dlm_reason(reason),
                     why && e.ok ? ": the walk accepted the draw and the recording did not; DLSS waits a few seconds" : "");
        }
        return 0;
    }
    if (record_dlss(st, d, &e, dst, cw, ch)) { atomic_fetch_add(&g_evals, 1); return 1; }
    atomic_fetch_add(&g_kept[DLR_FAILED], 1);
    vkb_dl_failed();
    static atomic_uint fails;
    if (atomic_fetch_add(&fails, 1) < 4) DLOG("DLSS could not record this frame: the game's upscale for a few seconds");
    return 0;
}

// count: vertices x instances. A full-screen pass (3..6 vertices, one instance) is not jittered; instanced quads (grass,
// foliage cards) are: left unjittered they sat still while DLSS took them for jittered samples, a sub-pixel wobble.
int vkb_dl_jittered(const vkb_dl_state *st, const p_set_rt *rt, int count) {
    return st->jit_on && rt->depth && rt->depth->serial == st->gdepth.serial && count > 6;
}
