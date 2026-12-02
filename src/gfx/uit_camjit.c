// [UIT 0491] The upscaler's jitter in the game's camera: see uit_camjit.h. Adapted from totk-pc-recomp
// (runtime/vk_dlaa.c vk_dlaa_camera_copied / cam_offset, MIT).
// Copyright (c) 2026 Valiantsin Dzerakh (the parts adapted from totk-pc-recomp; licenses/valentderah-totk-recomp.txt)
#include "uit_camjit.h"
#include "uit_camjit_math.h"
#include "vkb_dlss_math.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/logline.h"
#define LOG(...) uit_logline("[totk-dlss] " __VA_ARGS__)

extern const int main_camjit_patch __attribute__((weak));   // the lift's flag (main_table.c); none: an older lift
int vkb_dl_camjit_ready(uint32_t *cw, uint32_t *ch, unsigned *phases);   // vkb_dlss.c: DLSS / FSR 3.1 replaces the upscale

int uit_camjit_available(void) { return &main_camjit_patch && main_camjit_patch; }
int uit_camjit_wanted(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("TOTK_DLSS_CAM_JITTER"); v = e && *e == '1'; }
    return v;
}

enum { BLOCKS = 16, GIVEN = 256 };
static struct {
    pthread_mutex_t lk;
    uint64_t presents, moved;
    struct { uint64_t blk; float sx, sy; } cur[BLOCKS], given[GIVEN];
    int ncur;
    uint32_t ngiven, idx;
    float sx, sy;
} C = {PTHREAD_MUTEX_INITIALIZER};

int uit_camjit_on(void) {
    static int said;
    if (!uit_camjit_wanted()) return 0;
    if (!uit_camjit_available()) {
        if (!said++) LOG("[UIT 0491] TOTK_DLSS_CAM_JITTER: this build of the game has no camera hooks (the lift did not find the 1.4.3 calls): the viewport is jittered instead");
        return 0;
    }
    if (!said++) LOG("[UIT 0491] the upscaler's jitter goes into the game's camera (TOTK_DLSS_CAM_JITTER)");
    return 1;
}
void uit_camjit_present(void) { __atomic_add_fetch(&C.presents, 1, __ATOMIC_RELEASE); }

void uit_camjit_copied(int which, uint64_t dst, uint64_t off) {
    float *m = (float *)(uintptr_t)dst;
    uint64_t blk = dst - off;
    if (which == 0 && off != 0x70) return;
    pthread_mutex_lock(&C.lk);
    if (which == 0) {
        uint32_t cw = 0, ch = 0;
        unsigned ph = 16;
        int ready = vkb_dl_camjit_ready(&cw, &ch, &ph);
        if (!ready || !ucj_scene_camera(m, ch ? (float)cw / (float)ch : 0)) { pthread_mutex_unlock(&C.lk); return; }
        uint64_t pf = __atomic_load_n(&C.presents, __ATOMIC_ACQUIRE);
        if (pf != C.moved) {   // the first scene projection of a new frame: the next phase
            C.moved = pf, C.ncur = 0;
            double jx, jy;
            dlm_jitter(C.idx++ % (ph ? ph : 16) + 1, &jx, &jy);
            ucj_offset(jx, jy, cw, ch, &C.sx, &C.sy);
        }
        int i = 0;
        while (i < C.ncur && C.cur[i].blk != blk) i++;
        if ((C.sx != 0.0f || C.sy != 0.0f) && i < BLOCKS) {
            ucj_jitter_p(m, C.sx, C.sy);
            C.cur[i].blk = blk, C.cur[i].sx = C.sx, C.cur[i].sy = C.sy, C.ncur += i == C.ncur;
        }
    } else {
        for (int i = 0; i < C.ncur; i++)
            if (C.cur[i].blk == blk) {
                if (off != 0x30) {   // copied elsewhere in this block: its projection goes back to the game's own
                    ucj_unjitter_p((float *)(uintptr_t)(blk + 0x70), C.cur[i].sx, C.cur[i].sy);
                    C.cur[i] = C.cur[--C.ncur];
                    break;
                }
                ucj_jitter_vp(m, C.cur[i].sx, C.cur[i].sy);
                uint32_t g = C.ngiven++ % GIVEN;   // given only now that both matrices carry it
                C.given[g].blk = blk, C.given[g].sx = C.cur[i].sx, C.given[g].sy = C.cur[i].sy;
                break;
            }
    }
    pthread_mutex_unlock(&C.lk);
}

int uit_camjit_take(uint64_t blk, float *cam, float *sx, float *sy) {
    *sx = *sy = 0;
    if (!blk || !uit_camjit_wanted() || !uit_camjit_available()) return 0;
    float p02 = cam[28 + 2], p12 = cam[28 + 6];
    if (p02 == 0.0f && p12 == 0.0f) return 0;
    int found = 0;
    pthread_mutex_lock(&C.lk);
    for (uint32_t k = 0; k < GIVEN && k < C.ngiven && !found; k++) {
        uint32_t g = (C.ngiven - 1 - k) % GIVEN;   // newest first
        if (C.given[g].blk == blk && p02 == -C.given[g].sx && p12 == -C.given[g].sy) *sx = C.given[g].sx, *sy = C.given[g].sy, found = 1;
    }
    pthread_mutex_unlock(&C.lk);
    if (!found) return 0;   // the game's own off-centre camera, or an offset no longer in the ring
    ucj_unjitter_p(cam + 28, *sx, *sy);
    ucj_unjitter_vp(cam + 12, *sx, *sy);
    return 1;
}
