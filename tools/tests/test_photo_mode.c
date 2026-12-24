// [UIT 0585] Photo mode (src/host/uit_photo.c) against a pretend game: its memory where the real one's is, its pauses counted.
// cc -std=gnu11 -O1 -Wall -Isrc/host -Isrc/runtime -Isrc tools/tests/test_photo_mode.c -o /tmp/test_photo_mode -lm -lpthread && /tmp/test_photo_mode
#define _GNU_SOURCE
#include <stdio.h>
#include <sys/mman.h>
#include "../../src/host/uit_photo.c"
const int main_photo_patch = 1;
static uint64_t t_now = 1000000000ull;
static int pauses, blocked_, bad, n;
static float zoom = 1;
uint64_t runtime_now_ns(void) { return t_now; }
int uit_md_blocked(void) { return blocked_; }
void uit_fov_photo(float z) { zoom = z; }
uint64_t guest_call_args(uint64_t fn, int k, const uint64_t *a) {
    if (k != 1 || a[0] != PAUSE_NAME) bad++;
    if (fn == PAUSE_REQUEST) pauses++; else if (fn == PAUSE_RELEASE) pauses--; else bad++;
    return 1;
}
#define CHECK(x) do { n++; if (!(x)) bad++, printf("FAIL line %d: %s\n", __LINE__, #x); } while (0)
static void put64(uint64_t a, uint64_t v) { memcpy((void *)(uintptr_t)a, &v, 8); }
static void put32(uint64_t a, uint32_t v) { memcpy((void *)(uintptr_t)a, &v, 4); }
static void putf(uint64_t a, float v) { memcpy((void *)(uintptr_t)a, &v, 4); }
#define HEAP (MAIN_BASE + 0x5000000)
#define MGR (HEAP + 0x1000)
#define TABLE (HEAP + 0x2000)
#define SCREEN(i) (HEAP + 0x10000 + 0x1000ull * (i))
#define CAMERA(i) (HEAP + 0x30000 + 0x1000ull * (i))
static uint8_t *vis(int i) { return (uint8_t *)(uintptr_t)(SCREEN(i) + SCREEN_VISIBLE); }
static Cpu cpu;
static void camera(int i, double x) {   // the game's own camera, looking north from x, 10, 20
    memset(&cpu, 0, sizeof cpu);
    cpu.x[19] = CAMERA(i);
    set_d(&cpu, 1, x), set_d(&cpu, 2, 10), set_d(&cpu, 0, 20);
    set_d(&cpu, 3, x), set_d(&cpu, 4, 10), set_d(&cpu, 5, 15);
    set_s(&cpu, 7, 0), set_s(&cpu, 16, 1), set_s(&cpu, 6, 0);
    uit_photo_camera(&cpu);
}
// the camera of the menus, updated more often than any: found in the real game, where it was taken for the player's
static void menus(void) { cpu.x[19] = CAMERA(3); set_d(&cpu, 1, 0), set_d(&cpu, 2, 0), set_d(&cpu, 0, 10), set_d(&cpu, 3, 0), set_d(&cpu, 4, 0), set_d(&cpu, 5, 0); uit_photo_camera(&cpu); }
static void frame(void) { t_now += 16 * NS_MS; menus(), menus(), menus(); camera(0, 5); camera(0, 5); camera(2, 5); camera(1, 900); uit_photo_present(t_now); }
static float freg(int k) { float f; memcpy(&f, &cpu.v[k], 4); return f; }
int main(void) {
    if (mmap((void *)(uintptr_t)MAIN_BASE, 0x6000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == MAP_FAILED) { puts("test_photo_mode: skipped (no memory there)"); return 0; }
    for (int i = 0; i < 4; i++) putf(CAMERA(i) + 0x13c, 0.9f), putf(CAMERA(i) + 0x140, 1.7778f);
    CHECK(uit_photo_enter() != NULL && !uit_photo_active());   // nothing has run yet
    frame();
    CHECK(uit_photo_enter() == NULL && uit_photo_active());
    for (int i = 0; i < 6; i++) frame();
    CHECK(!uit_photo_active() && pauses == 0 && uit_photo_note());   // the game has no pauses yet: refused, nothing left behind
    // the game as it is in play
    put64(PAUSE_MGR, HEAP + 0x100), put32(HEAP + 0x100, 2), put64(HEAP + 0x108, HEAP + 0x200);
    put32(HEAP + 0x200 + 8, 7), put32(HEAP + 0x220 + 8, PAUSE_NAME);
    put64(SCREENS_GOT, HEAP + 0x300), put64(HEAP + 0x300, MGR), put32(MGR + 8, 4), put64(MGR + 0x10, TABLE);
    for (int i = 0; i < 3; i++) put64(TABLE + 8 * i, SCREEN(i));   // the fourth is empty
    *vis(0) = 1, *vis(1) = 0, *vis(2) = 1;
    blocked_ = 1; CHECK(uit_photo_enter() != NULL); blocked_ = 0;
    CHECK(uit_photo_enter() == NULL);
    frame();
    CHECK(pauses == 0 && dreg(&cpu, 1) == 900);   // still looking which camera it is
    for (int i = 0; i < 6; i++) frame();
    CHECK(pauses == 1 && !*vis(0) && !*vis(1) && !*vis(2));
    camera(1, 900); CHECK(dreg(&cpu, 1) == 900);   // another camera keeps its place
    camera(0, 5); CHECK(fabs(dreg(&cpu, 1) - 5) < 1e-9 && fabs(dreg(&cpu, 5) - 16) < 1e-9 && fabs(freg(16) - 1) < 1e-6);
    UitPhotoIn in = {.ahead = 1, .speed = 5, .zoom = 1};
    uit_photo_input(&in);
    for (int i = 0; i < 60; i++) frame();
    camera(0, 5); CHECK(dreg(&cpu, 0) < 16 && zoom < 0.6f && fabs(dreg(&cpu, 1) - 5) < 1e-6);
    { double z = dreg(&cpu, 0); camera(2, 5); CHECK(dreg(&cpu, 0) == z); menus(); CHECK(dreg(&cpu, 0) == 10); }   // the player's other camera goes along, the menus' stays
    *vis(1) = 1; frame(); CHECK(!*vis(1));   // the game shows a screen meanwhile: hidden, and it comes back later
    in = (UitPhotoIn){0}; uit_photo_input(&in); uit_photo_home(); frame();
    camera(0, 5); CHECK(fabs(dreg(&cpu, 0) - 20) < 1e-6);
    uit_photo_look(0.5, 0.1); frame(); camera(0, 5); CHECK(dreg(&cpu, 3) > 5 && dreg(&cpu, 4) > 10);
    uit_photo_leave(); frame();
    CHECK(!uit_photo_active() && pauses == 0 && zoom == 1 && *vis(0) == 1 && *vis(1) == 1 && *vis(2) == 1);
    camera(0, 5); CHECK(dreg(&cpu, 3) == 5 && !uit_photo_note());
    // left again before it began
    CHECK(!uit_photo_enter()); uit_photo_leave(); for (int i = 0; i < 9; i++) frame();
    CHECK(!uit_photo_active() && pauses == 0);
    // a menu opens before it begins: no camera any more
    CHECK(!uit_photo_enter()); for (int i = 0; i < 80; i++) t_now += 16 * NS_MS, uit_photo_present(t_now);
    CHECK(!uit_photo_active() && pauses == 0 && uit_photo_note());
    // the camera stops while it is on (loading): everything is given back
    frame(); CHECK(!uit_photo_enter()); for (int i = 0; i < 9; i++) frame();
    CHECK(pauses == 1 && !*vis(0));
    put32(MGR + 8, 1);   // and two screens are gone by then
    for (int i = 0; i < 200; i++) t_now += 16 * NS_MS, uit_photo_present(t_now);
    CHECK(!uit_photo_active() && pauses == 0 && *vis(0) == 1 && *vis(2) == 0 && uit_photo_note());
    // broken numbers are never taken
    frame(); CHECK(!uit_photo_enter()); putf(CAMERA(0) + 0x13c, 0), putf(CAMERA(1) + 0x13c, 9), putf(CAMERA(2) + 0x13c, 0);
    for (int i = 0; i < 9; i++) frame();
    CHECK(pauses == 0); uit_photo_leave(); frame(); CHECK(!uit_photo_active());
    printf("photo mode: %d checks, %d failed\n", n, bad);
    return bad != 0;
}
