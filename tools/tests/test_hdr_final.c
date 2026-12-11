// [UIT 0492] src/gfx/vkb_hdr.c's choice of the game's float frame (the rest of the port stood in for), also with the
// draws of a frame recorded by several threads in any order:
//   cc -O1 -Wall -Isrc/gfx -Isrc/gfx/nvn/include -Isrc tools/tests/test_hdr_final.c src/gfx/vkb_hdr.c src/gfx/vkb_hdr_spv.c -lpthread
#include "vkb_hdr.h"
#include "../vk/present_hdr.h"

#include <pthread.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>

int uit_hdr_on(void) { return 1; }
const uint32_t *uit_hdr_tonemap_spv(size_t *words) { static const uint32_t w[1]; *words = 0; return w; }
void uit_hdr_support_values(float out[4]) { out[0] = out[1] = out[2] = out[3] = 0; }
void vkb_support_write(uint32_t off, const void *p, size_t n) { (void)off; (void)p; (void)n; }

static int fails;
#define CHECK(x, ...) do { if (!(x)) { fails++; printf("FAIL %d: %s: ", __LINE__, #x); printf(__VA_ARGS__); printf("\n"); } } while (0)

static vkb_image win[3], hud, other, scene;
typedef struct { vkb_image *dst, *src; } drawn;
static drawn g_draws[3000];
static int g_n;
static _Atomic int g_at;
static void *rec(void *u) {   // a recording thread: takes draws in whatever order they come
    (void)u;
    for (int i; (i = atomic_fetch_add(&g_at, 1)) < g_n;) vkb_hdr_drawn(g_draws[i].dst, g_draws[i].src);
    return NULL;
}
static void frame_mt(int threads) {   // the frame's draws, shuffled, by several threads
    for (int i = g_n - 1; i > 0; i--) { int j = rand() % (i + 1); drawn t = g_draws[i]; g_draws[i] = g_draws[j]; g_draws[j] = t; }
    atomic_store(&g_at, 0);
    pthread_t t[8];
    for (int i = 0; i < threads; i++) pthread_create(&t[i], NULL, rec, NULL);
    for (int i = 0; i < threads; i++) pthread_join(t[i], NULL);
}
static void scene_draws(void) {   // many draws elsewhere
    g_n = 0;
    for (int i = 0; i < 2000; i++) g_draws[g_n++] = (drawn){i & 1 ? &scene : &hud, NULL};
}

int main(void) {
    for (int i = 0; i < 3; i++) win[i].width = 1920, win[i].height = 1080;
    hud.width = 1920, hud.height = 1080, hud.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    CHECK(vkb_hdr_source(&win[0]) == NULL, "nothing drawn: none");
    // the game's frames, three window textures in turn: the final copy only
    int ok = 1;
    for (int f = 0; f < 30; f++) {
        vkb_image *w = &win[f % 3];
        vkb_hdr_drawn(&scene, NULL);
        vkb_hdr_drawn(w, &hud);
        ok &= vkb_hdr_source(w) == &hud;
    }
    CHECK(ok, "the final copy into each of three window textures is found every frame");
    // a draw into the window after the copy (e.g. a HUD drawn straight into it): SDR that frame, found again after
    vkb_hdr_drawn(&win[0], &hud);
    vkb_hdr_drawn(&win[0], NULL);
    CHECK(vkb_hdr_source(&win[0]) == NULL, "another draw into the window texture: none this frame");
    vkb_hdr_drawn(&win[0], &hud);
    CHECK(vkb_hdr_source(&win[0]) == &hud, "the next frame: found again");
    // a frame with no copy (menu drawn straight into the window): none
    vkb_hdr_drawn(&win[1], NULL);
    CHECK(vkb_hdr_source(&win[1]) == NULL, "no copy this frame: none");
    // copies from two different float targets: unsure, none
    other = hud;
    vkb_hdr_drawn(&win[2], &hud);
    vkb_hdr_drawn(&win[2], &other);
    CHECK(vkb_hdr_source(&win[2]) == NULL, "two float sources in one frame: none");
    // the float target destroyed: forgotten
    vkb_hdr_drawn(&win[0], &hud);
    vkb_hdr_image_gone(&hud);
    CHECK(vkb_hdr_source(&win[0]) == NULL, "source destroyed: none");
    vkb_hdr_drawn(&win[0], &hud);
    vkb_hdr_image_gone(&win[0]);
    CHECK(vkb_hdr_source(&win[0]) == NULL, "window texture destroyed: none");
    // several recording threads, any order: 200 frames each way
    int good = 0, bad_ok = 0;
    for (int f = 0; f < 200; f++) {
        scene_draws();
        g_draws[g_n++] = (drawn){&win[f % 3], &hud};
        frame_mt(3);
        int g1 = vkb_hdr_source(&win[f % 3]) == &hud;
        if (!g1) printf("  missed frame %d\n", f);
        good += g1;
        scene_draws();
        g_draws[g_n++] = (drawn){&win[f % 3], &hud};
        g_draws[g_n++] = (drawn){&win[f % 3], NULL};   // in any order relative to the copy
        frame_mt(3);
        bad_ok += vkb_hdr_source(&win[f % 3]) == NULL;
    }
    CHECK(good == 200 && bad_ok == 200, "recorded by 3 threads in any order: found %d/200, refused %d/200", good, bad_ok);
    printf(fails ? "%d failed\n" : "ok: float frame choice (single thread, three window textures, 3 recording threads in any order)\n", fails);
    return fails != 0;
}
