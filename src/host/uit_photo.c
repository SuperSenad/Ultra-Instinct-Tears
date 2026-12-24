// [UIT 0585] Photo mode (uit_photo.h).
//
// How it holds the game still: the game has pauses by name, each counted (engine's PauseMgr). "AutoBuilderPause" is the one
// it uses itself while you choose an Autobuild: everything stands still but the camera moves and the picture goes on. Photo
// mode asks for it (main+0x9a8a7c, w0 = the name's MurmurHash3) and gives it back (main+0x10a9184), as the game's own AI
// steps "OneShotPauseMgrRequestPause" / "...RequestReleasePause" do. As it is counted, it never ends a pause of the game's.
//
// The camera: main+0x628460 turns a camera's place, target and up (doubles / floats, at +0xe8, +0x110, +0x128 of the object in
// x19) into the matrix everything is drawn with. The hook sits at main+0x6287a4, where all of them are in registers
// (d1 d2 d0, d3 d4 d5, s7 s16 s6), and changes only those: the game's own camera stays where it was and goes on from there.
// The view angle goes through the field of view's own patch (uit_fov.c).
//
// The HUD: the game's screens are a list (main+0x3960158 -> manager; count +8, table +0x10), each with a "visible" byte at
// +0x170, which the game's own "SeqOneShotSetScreenVisible" writes. They are all 0 meanwhile, and get their own value back.
//
// Ways out: leaving, the camera no longer running (loading, a menu that opened after all) and the window closing.
#include "uit_photo.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "mouse_direct.h"
#include "uit_fov.h"

extern const int main_photo_patch __attribute__((weak));   // the lift's flag (main_table.c); none: an older lift
int uit_photo_available(void) { return &main_photo_patch && main_photo_patch; }

#define PAUSE_NAME 0xa74d09cau          // MurmurHash3("AutoBuilderPause")
#define PAUSE_REQUEST (MAIN_BASE + 0x9a8a7c)
#define PAUSE_RELEASE (MAIN_BASE + 0x10a9184)
#define PAUSE_MGR (MAIN_BASE + 0x3add388)
#define SCREENS_GOT (MAIN_BASE + 0x3960158)
#define SCREEN_VISIBLE 0x170
#define NS_MS 1000000ull
#define QUIET_NS (400 * NS_MS)          // no camera for this long: not in play

enum { OFF, ASKED, ON, LEAVING };
static _Atomic int state;
static _Atomic uint64_t asked_at, camera_at;
static const char *_Atomic note;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;   // the camera and what is held (short: numbers only)
static UitPhotoCam cam, first;
static UitPhotoIn held;
static double look_yaw, look_pitch, wheel;
static uint64_t step_at;
static int go_home, paused;

// the camera objects seen while it starts: which one is the player's
typedef struct { uint64_t object; UitV3 at, to; int n; } Seen;
static Seen seen[8];
static int nseen;
static uint64_t mine;                    // the object the picture is taken with
static uint64_t mine_too[7];             // others at the same place (the game keeps two for the player): they go where it goes
static int ntoo;

static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static uint32_t rd32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static float rdf(uint64_t a) { float v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static int guest_ptr(uint64_t a) { return a >= GUEST_LO && a < GUEST_HI && !(a & 7); }
static double dreg(const Cpu *c, int n) { double d; memcpy(&d, &c->v[n], 8); return d; }
static void set_d(Cpu *c, int n, double d) { uint64_t b; memcpy(&b, &d, 8); c->v[n] = b; }
static void set_s(Cpu *c, int n, float f) { uint32_t b; memcpy(&b, &f, 4); c->v[n] = b; }

// ---------------------------------------------------------------- the HUD
#define SCREENS 512
static struct { uint64_t screen; uint8_t was; } hidden[SCREENS];
static int nhidden;
static int screens(uint64_t *table) {
    uint64_t slot = rd64(SCREENS_GOT);
    uint64_t mgr = guest_ptr(slot) ? rd64(slot) : 0;
    if (!guest_ptr(mgr)) return 0;
    uint32_t n = rd32(mgr + 8);
    *table = rd64(mgr + 0x10);
    return guest_ptr(*table) && n <= SCREENS ? (int)n : 0;
}
static void hud_hide(void) {   // every frame: a screen that opens meanwhile too
    uint64_t t = 0;
    int n = screens(&t);
    for (int i = 0; i < n; i++) {
        uint64_t s = rd64(t + 8 * (uint64_t)i);
        if (!guest_ptr(s)) continue;
        uint8_t *v = (uint8_t *)(uintptr_t)(s + SCREEN_VISIBLE);
        int k = 0;
        while (k < nhidden && hidden[k].screen != s) k++;
        if (k == nhidden) {
            if (nhidden == SCREENS) continue;
            hidden[nhidden].screen = s, hidden[nhidden++].was = *v;
        } else if (*v) hidden[k].was = *v;   // the game showed it again: that is what it gets back
        *v = 0;
    }
}
static void hud_back(void) {   // only screens that are still there
    uint64_t t = 0;
    int n = screens(&t);
    for (int i = 0; i < n; i++) {
        uint64_t s = rd64(t + 8 * (uint64_t)i);
        for (int k = 0; k < nhidden; k++)
            if (hidden[k].screen == s && guest_ptr(s)) *(uint8_t *)(uintptr_t)(s + SCREEN_VISIBLE) = hidden[k].was;
    }
    nhidden = 0;
}

// ---------------------------------------------------------------- starting and ending (a game thread)
static int pause_known(void) {   // the game has set up its pauses, with this one among them
    uint64_t m = rd64(PAUSE_MGR);
    if (!guest_ptr(m)) return 0;
    uint32_t n = rd32(m);
    uint64_t t = rd64(m + 8);
    if (!guest_ptr(t) || n > 256) return 0;
    for (uint32_t i = 0; i < n; i++) if (rd32(t + 32ull * i + 8) == PAUSE_NAME) return 1;
    return 0;
}
static void end_now(void) {   // state is LEAVING and this thread took it
    if (paused) { uint64_t a = PAUSE_NAME; paused = 0; guest_call_args(PAUSE_RELEASE, 1, &a); }
    hud_back();
    uit_fov_photo(1.0f);
    fprintf(stderr, "[photo] off\n");
    atomic_store(&state, OFF);
}
static void fail(const char *why) { atomic_store(&note, why); }

// Menus have a camera of their own that is always there and never moves: at 0, 0, 10, looking at 0, 0, 0.
static int menu_camera(const Seen *s) { return fabs(s->at.x) < 0.01 && fabs(s->at.y) < 0.01 && fabs(s->at.z - 10) < 0.01; }
static int same_place(const UitV3 *a, const UitV3 *b) { return fabs(a->x - b->x) < 0.5 && fabs(a->y - b->y) < 0.5 && fabs(a->z - b->z) < 0.5; }
// The one the player sees: not the menus', with usable numbers; the most often updated, then the first
static int pick(void) {
    int b = -1;
    for (int i = 0; i < nseen; i++) {
        float fov = rdf(seen[i].object + 0x13c);
        fprintf(stderr, "[photo] camera %d: %#llx, %d updates, at %.1f %.1f %.1f, view %.3f, shape %.3f\n", i, (unsigned long long)seen[i].object, seen[i].n,
                seen[i].at.x, seen[i].at.y, seen[i].at.z, fov, rdf(seen[i].object + 0x140));
        if (!(fov > 0.05f && fov < 3.0f) || menu_camera(&seen[i])) continue;
        if (b < 0 || seen[i].n > seen[b].n) b = i;
    }
    return b;
}

void uit_photo_camera(Cpu *c) {
    uint64_t now = runtime_now_ns(), object = c->x[19];
    atomic_store_explicit(&camera_at, now, memory_order_release);
    int st = atomic_load_explicit(&state, memory_order_acquire);
    if (__builtin_expect(st == OFF, 1)) return;
    UitV3 at = {dreg(c, 1), dreg(c, 2), dreg(c, 0)}, to = {dreg(c, 3), dreg(c, 4), dreg(c, 5)};
    if (st == ASKED) {
        int start = 0;
        pthread_mutex_lock(&lock);
        int i = 0;
        while (i < nseen && seen[i].object != object) i++;
        if (i == nseen && nseen < 8) seen[nseen++] = (Seen){.object = object};
        if (i < nseen) seen[i].at = at, seen[i].to = to, seen[i].n++;
        if (now - atomic_load(&asked_at) > 60 * NS_MS && !mine) {   // a few frames looked at
            int b = pick();
            if (b >= 0 && uph_start(&cam, seen[b].at, seen[b].to)) {
                mine = seen[b].object, first = cam, step_at = now, start = 1, ntoo = 0;
                for (int k = 0; k < nseen; k++) if (k != b && ntoo < 7 && same_place(&seen[k].at, &seen[b].at)) mine_too[ntoo++] = seen[k].object;
            }
        }
        pthread_mutex_unlock(&lock);
        if (!start) return;
        int expect = ASKED;
        uint64_t a = PAUSE_NAME;
        if (!pause_known()) { fail("Photo mode is not ready yet. Try again in a moment."); atomic_compare_exchange_strong(&state, &expect, OFF); return; }
        guest_call_args(PAUSE_REQUEST, 1, &a);
        paused = 1;
        fprintf(stderr, "[photo] on: the camera at %.1f %.1f %.1f\n", first.pos.x, first.pos.y, first.pos.z);
        if (!atomic_compare_exchange_strong(&state, &expect, ON)) { atomic_store(&state, LEAVING); return; }   // left again meanwhile: the next frame gives the pause back
        st = ON;
    }
    if (st != ON) return;
    int main_one = object == mine, ours = main_one;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < ntoo; i++) ours |= object == mine_too[i];
    if (!ours) { pthread_mutex_unlock(&lock); return; }
    if (main_one) {
        UitPhotoIn in = held;
        in.look_yaw = look_yaw, in.look_pitch = look_pitch, look_yaw = look_pitch = 0;
        double dt = (double)(now - step_at) * 1e-9;
        step_at = now;
        if (go_home) go_home = 0, uph_reset(&cam, &first);
        cam.zoom = uph_clamp(cam.zoom * exp(-wheel * 0.08), UIT_PHOTO_ZOOM_MIN, UIT_PHOTO_ZOOM_MAX), wheel = 0;
        uph_step(&cam, &in, dt);
    }
    UitPhotoCam k = cam;
    pthread_mutex_unlock(&lock);
    UitV3 f = uph_forward(&k), u = uph_up(&k);
    set_d(c, 1, k.pos.x), set_d(c, 2, k.pos.y), set_d(c, 0, k.pos.z);
    set_d(c, 3, k.pos.x + f.x * 4), set_d(c, 4, k.pos.y + f.y * 4), set_d(c, 5, k.pos.z + f.z * 4);
    set_s(c, 7, (float)u.x), set_s(c, 16, (float)u.y), set_s(c, 6, (float)u.z);
    uit_fov_photo((float)k.zoom);
    if (atomic_load(&state) != ON) uit_fov_photo(1.0f);   // [UIT 0596] ended meanwhile on the other thread: the game's own view angle stays
}

void uit_photo_present(uint64_t now) {
    int st = atomic_load_explicit(&state, memory_order_acquire);
    if (__builtin_expect(st == OFF, 1)) return;
    uint64_t cam_t = atomic_load_explicit(&camera_at, memory_order_acquire);
    int quiet = now > cam_t && now - cam_t > QUIET_NS;
    if (st == ASKED) {
        uint64_t a = atomic_load(&asked_at);
        if ((quiet || now - a > 2000 * NS_MS) && now > a && now - a > QUIET_NS) {
            int e = ASKED;
            if (atomic_compare_exchange_strong(&state, &e, OFF)) fail("Photo mode works while you play, not in menus or scenes.");
        }
        return;
    }
    if (st == ON) {
        if (now > cam_t && now - cam_t > 5 * QUIET_NS) { fail("Photo mode ended: the game's camera stopped."); atomic_store(&state, LEAVING); }
        else { hud_hide(); return; }
    }
    end_now();   // LEAVING: here, once a frame on one thread, never twice
}

// ---------------------------------------------------------------- the window thread
const char *uit_photo_enter(void) {
    if (!uit_photo_available()) return "Needs the game rebuilt with this version (About > Rebuild the game).";
    if (atomic_load(&state) != OFF) return NULL;
    uint64_t now = runtime_now_ns(), t = atomic_load(&camera_at);
    if (!t || now - t > QUIET_NS || uit_md_blocked()) return "Photo mode works while you play, not in menus or scenes.";
    pthread_mutex_lock(&lock);
    nseen = 0, mine = 0, ntoo = 0, look_yaw = look_pitch = wheel = 0, go_home = 0;
    memset(&held, 0, sizeof held);
    pthread_mutex_unlock(&lock);
    atomic_store(&note, NULL);
    atomic_store(&asked_at, now);
    atomic_store(&state, ASKED);
    return NULL;
}
void uit_photo_leave(void) {
    int e = ASKED;
    if (atomic_compare_exchange_strong(&state, &e, LEAVING)) return;
    e = ON;
    atomic_compare_exchange_strong(&state, &e, LEAVING);
}
int uit_photo_active(void) { return atomic_load_explicit(&state, memory_order_acquire) != OFF; }
const char *uit_photo_note(void) { return atomic_exchange(&note, NULL); }
void uit_photo_input(const UitPhotoIn *in) { pthread_mutex_lock(&lock); held = *in; pthread_mutex_unlock(&lock); }
void uit_photo_look(double y, double p) { pthread_mutex_lock(&lock); look_yaw += y, look_pitch += p; pthread_mutex_unlock(&lock); }
void uit_photo_wheel(double s) { pthread_mutex_lock(&lock); wheel += s; pthread_mutex_unlock(&lock); }
void uit_photo_home(void) { pthread_mutex_lock(&lock); go_home = 1; pthread_mutex_unlock(&lock); }
