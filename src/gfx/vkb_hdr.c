// [UIT 0492] HDR10 on the replayer's side (see vkb_hdr.h).
// The game draws its tonemapped frame and HUD into a float target and copies that, full screen, into the 8-bit window
// texture at the end. With the tonemap swapped (vkb_hdr_spv.c) the float target holds values above the HUD's white
// that the 8-bit copy would cut, so the present takes the float target itself. Recognised per draw (vkb_draw.c): a
// draw whose fragment shader reads one texture, of a float format and the target's size, with no depth target; any
// other draw into that texture in the same frame undoes it (the present then shows the 8-bit texture, as SDR at the
// HUD's brightness: menus and movies, or a frame drawn another way). Fails closed: nothing found, nothing changed.
#include "vkb_hdr.h"
#include "vkb_hdr_spv.h"
#include "../vk/present_hdr.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "../runtime/logline.h"
#define VLOG(...) uit_logline("[totk-hdr] " __VA_ARGS__)

int vkb_hdr_on(void) {
    static _Atomic int v = -1;
    int r = atomic_load_explicit(&v, memory_order_relaxed);
    if (r < 0) { r = uit_hdr_on(); atomic_store(&v, r); }
    return r;
}

// The textures the game presents (two or three, in turn) with the float target last copied into each. The recording
// threads (TOTK_VK_RECORD_THREADS) record a frame's draws out of order, so the rule does not depend on order: a frame's
// presented texture has its float frame only when every draw into it in that frame was a copy from that one target.
enum { WINS = 8 };
typedef struct { const vkb_image *_Atomic dst; const vkb_image *src; uint32_t copies, other; } hdr_win_t;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static hdr_win_t g_win[WINS];
static unsigned g_next;   // under g_mu: the entry the next new texture takes
static _Atomic uint64_t g_found, g_missed;

static hdr_win_t *find(const vkb_image *dst) {
    for (int i = 0; i < WINS; i++) if (atomic_load_explicit(&g_win[i].dst, memory_order_relaxed) == dst) return &g_win[i];
    return NULL;
}
void vkb_hdr_drawn(vkb_image *dst, vkb_image *src) {
    if (!src && !find(dst)) return;   // most draws: not into a texture a float frame was copied into
    pthread_mutex_lock(&g_mu);
    hdr_win_t *w = find(dst);
    if (!w && src) {
        w = &g_win[g_next++ % WINS];
        atomic_store(&w->dst, dst);
        w->src = src; w->copies = w->other = 0;
    }
    if (w) {
        if (src && src == w->src) w->copies++;
        else if (src) {   // another float target: taken when it is the frame's first copy (a new size of the HUD
            if (w->copies) w->other++;   // target), else two in one frame: this frame is not sure
            w->src = src; w->copies = 1;
        }
        else w->other++;
    }
    pthread_mutex_unlock(&g_mu);
}

vkb_image *vkb_hdr_source(const vkb_image *win) {
    pthread_mutex_lock(&g_mu);
    hdr_win_t *w = find(win);
    vkb_image *s = w && w->copies && !w->other ? (vkb_image *)w->src : NULL;
    if (w) w->copies = w->other = 0;   // the next frame counts again
    pthread_mutex_unlock(&g_mu);
    uint64_t n = atomic_fetch_add(s ? &g_found : &g_missed, 1) + 1;
    static _Atomic int said_found;
    if (s && !atomic_exchange(&said_found, 1))
        VLOG("the game's float frame found (%ux%u, format %d): HDR picture", s->width, s->height, (int)s->format);
    if (!s && n == 600 && !atomic_load(&g_found))
        VLOG("no float frame in the first 600 frames: the picture is SDR at the HUD brightness (menus and movies are; a "
             "scene should not be)");
    return s;
}

void vkb_hdr_image_gone(const vkb_image *im) {
    int mine = 0;   // most images: none of these (a stale src read only takes the lock for nothing)
    for (int i = 0; i < WINS; i++) mine |= atomic_load_explicit(&g_win[i].dst, memory_order_relaxed) == im || g_win[i].src == im;
    if (!mine) return;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < WINS; i++)
        if (atomic_load(&g_win[i].dst) == im || g_win[i].src == im) { atomic_store(&g_win[i].dst, NULL); g_win[i].src = NULL; g_win[i].copies = g_win[i].other = 0; }
    pthread_mutex_unlock(&g_mu);
}

void vkb_hdr_shader(uint32_t **spv, size_t *nbytes, const char *key) {
    if (!vkb_hdr_on()) return;
    size_t words = *nbytes / 4, rw = 0;
    const uint32_t *repl = uit_hdr_tonemap_spv(&rw);
    static _Atomic int tonemaps, fsrs;
    if (vkb_hdr_tonemap_swap(spv, &words, repl, rw) == 1) {
        *nbytes = words * 4;
        if (atomic_fetch_add(&tonemaps, 1) < 4) VLOG("the game's tonemap (shader %.16s) replaced by the HDR tonemap", key);
        return;
    }
    int n = vkb_hdr_fsr_unclamp(*spv, &words);
    if (n) {
        *nbytes = words * 4;
        if (atomic_fetch_add(&fsrs, 1) < 4) {
            if (n > 0) VLOG("the game's FSR 1 pass (shader %.16s): %d output clamps removed", key, n);
            else VLOG("the game's FSR 1 pass (shader %.16s): no output clamp found, left as is (highlights cut at the HUD's white)", key);
        }
    }
}

void vkb_hdr_frame(void) {
    if (!vkb_hdr_on()) return;
    float v[4];
    uit_hdr_support_values(v);
    vkb_support_write(UIT_HDR_SUPPORT_OFF, v, sizeof v);
}
