// [UIT 0510] The direct mouse camera. Idea from totk-pc-recomp's direct mouse mode (MIT): which code of TotK 1.4.3
// reads the camera's input and where its free camera keeps its angles. Written anew for this port; no code copied.
//
// Why: through the right stick (mouse_aim.h) the mouse is cut down by the game's stick handling: its radial dead zone,
// its response curve (StickExponent), the radius clamp at full tilt (the camera's top speed), and the free camera's
// own extra curve and filters on the vertical axis. Small movements are lost or late and fast ones are capped.
//
// How (tools/lifter/patches.py puts five calls into the translated game code, each checked against the 1.4.3
// instruction it sits on, all or none):
//  - camera input (main+0x874cb4, where the camera's input update stores the processed stick's x at input+0x420, after
//    the dead zone, clamp and curve): the counts the window thread gathered since the last step become this step's
//    yaw / pitch change in degrees (mouse_direct_math.h uit_md_angles), with the game's own invert options. Its flags
//    (w21) say whether the camera takes input now (bit 0 set: a menu or a scene has it).
//  - camera activity (main+0x874d7c): a step the mouse moved in counts as player input for the camera (flags in w8),
//    as a moved stick does, so the camera does not swing back behind Link on its own while the mouse turns it.
//  - free camera begin (main+0x18e444, object in x0, its input object at +0x20) and angles (main+0x18f108, the final
//    pitch and yaw at sp+0x44 / sp+0x48): the change is added to the final angles, and the camera's own pitch (+0x108)
//    and yaw (+0x120) are moved with them so the next step starts there. The pitch the mouse set is held (the camera
//    would otherwise ease back to its own target) until a controller's vertical input, an aim or a lock-on takes over.
//  - free camera state (main+0x18ea34): the manual-orbit state (4) would integrate the distance from the stick the
//    mouse no longer moves; the automatic one (3) keeps the game's own distance easing.
//  - the other cameras (mouse_direct_sites.h MD_SITE: aiming, the scope, the abilities, the horse, the Purah Pad
//    camera, lock-on, wall and waterfall climbing, shield surfing, the Zonai boards, conversations): each turns by the
//    stick it loads times its own speed and adds that to an angle it loads. The stick it loads has only the
//    controller in it (the mouse never went into the stick); the angle gets the mouse's degrees, once a sample.
//  - Ultrahand (main+0x1d59460): its own input, after its curves, gets the mouse's movement (x at sp+0x60, y in s15);
//    a shake of the mouse swings the right stick, so a fused part still comes off.
// The game stays in charge of everything else: collision, lock-on, scenes. A camera none of the hooks reaches for
// UNHOOKED_STEPS steps (Autobuild's, Recall's cursor ...) gets the mouse through the right stick, as before; the
// counts go one way or the other, never both.
#include "mouse_direct.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "mouse_direct_math.h"
#include "../runtime/cpu.h"

uint64_t runtime_now_ns(void);

extern const int main_mouse_direct_patch __attribute__((weak));   // the lift's flag (main_table.c); none: an older lift
int uit_md_available(void) { return &main_mouse_direct_patch && main_mouse_direct_patch; }

#define UNHOOKED_STEPS 2                  // camera steps without the free camera before the stick takes the mouse
#define HOLD_STALE_NS 100000000ull        // a held pitch not stepped for this long settles on the camera's own
#define MENU_NS 500000000ull              // the camera stopped this long: the pointer may be shown
#define BTN_R 128u
#define BTN_ZR 512u

extern float totk_frame_step[];   // fps_unlock.c: {seconds * 30, ...}, the game's 30 Hz frame ratio
int totk_fps_realtime(void);

static pthread_mutex_t md_lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int md_want = 1, md_invert;
static _Atomic double md_sens = 1.0, md_aim = -1;
// The counts not yet taken, and when they were last taken (md_lock)
static double acc_x, acc_y;
static uint64_t acc_taken;
// The camera steps
static _Atomic uint64_t last_step, blocked_since, buttons_held;
static _Atomic uint64_t hand_step;   // Ultrahand's input last ran
static atomic_int step_hooked, unhooked = UNHOOKED_STEPS, blocked, picker, ever_stepped, shake_side;
static int hand_active(uint64_t now) {
    uint64_t h = atomic_load_explicit(&hand_step, memory_order_acquire);
    return h && now - h < UIT_MD_FRESH_NS;
}
int uit_md_shake(void) { return atomic_load_explicit(&shake_side, memory_order_relaxed); }
static double frame_ratio(void) {   // the game multiplies its turns by this; 1 a frame at the game's own 30 fps
    float r = totk_fps_realtime() ? totk_frame_step[0] : 1.0f;
    return isfinite(r) && r > 0 ? r : 1.0;
}

typedef struct {
    uint64_t object, generation, when;   // the camera input object of this step
    float pad[2];                         // the controller's part (after the game's invert options)
    float angle[2];                       // the mouse's yaw / pitch change, degrees
    float hand[2];                        // the mouse's part of Ultrahand's input
    int moved, enabled, swing;            // swing: a shake has the stick's x (the cameras take x as 0 then)
} Sample;
static Sample sample;   // md_lock

typedef struct { uint64_t object, input, generation, seen; float pitch; int hold, resume; } Track;
static Track tracks[16];   // md_lock: one per free camera object (two exist while the game blends cameras)

static _Thread_local uint64_t active_object;   // camera input -> activity, the same step on the same thread
static _Thread_local struct { uint64_t object; Sample s; } pending;   // orbit begin -> angles

static float rdf(uint64_t a) { float f; memcpy(&f, (const void *)(uintptr_t)a, 4); return f; }
static void wrf(uint64_t a, float f) { memcpy((void *)(uintptr_t)a, &f, 4); }
static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static uint32_t rd32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static uint8_t rd8(uint64_t a) { return *(const volatile uint8_t *)(uintptr_t)a; }
static float vreg(const Cpu *c, int n) { float f; memcpy(&f, &c->v[n], 4); return f; }

int uit_md_direct(void) { return atomic_load_explicit(&md_want, memory_order_relaxed) && uit_md_available(); }

void uit_md_setup(int direct, double sens, double aim_mult, int invert_y) {
    atomic_store(&md_want, !!direct);
    atomic_store(&md_sens, sens > 0 && sens <= 10 ? sens : 1.0);
    atomic_store(&md_aim, aim_mult > 0 && aim_mult <= 3 ? aim_mult : -1);
    atomic_store(&md_invert, !!invert_y);
}

void uit_md_add(double dx, double dy) {
    if (!(dx == dx) || !(dy == dy)) return;
    pthread_mutex_lock(&md_lock);
    acc_x += dx;
    acc_y += dy;
    pthread_mutex_unlock(&md_lock);
}

void uit_md_clear(void) {
    pthread_mutex_lock(&md_lock);
    acc_x = acc_y = 0;
    pthread_mutex_unlock(&md_lock);
}

// Counts gathered with no one taking them for longer than a fresh sample (a pause, loading) are dropped, so nothing
// turns on its own afterwards
void uit_md_take(uint64_t now, double *dx, double *dy) {
    pthread_mutex_lock(&md_lock);
    int stale = !acc_taken || now - acc_taken > UIT_MD_FRESH_NS;
    *dx = stale ? 0 : acc_x;
    *dy = stale ? 0 : acc_y;
    acc_x = acc_y = 0;
    acc_taken = now;
    pthread_mutex_unlock(&md_lock);
}

int uit_md_stick_owns(uint64_t now) {
    if (!uit_md_direct()) return 1;
    uint64_t last = atomic_load_explicit(&last_step, memory_order_acquire);
    return !last || now - last > UIT_MD_FRESH_NS || atomic_load_explicit(&unhooked, memory_order_relaxed) >= UNHOOKED_STEPS;
}

void uit_md_set_buttons(uint64_t b, int pick) {
    atomic_store_explicit(&buttons_held, b, memory_order_relaxed);
    atomic_store_explicit(&picker, !!pick, memory_order_relaxed);
}

int uit_md_menu(uint64_t now) {
    if (!uit_md_direct() || !atomic_load_explicit(&ever_stepped, memory_order_relaxed)) return 0;
    uint64_t last = atomic_load_explicit(&last_step, memory_order_acquire);
    if (now > last && now - last >= MENU_NS) return 1;
    uint64_t since = atomic_load_explicit(&blocked_since, memory_order_relaxed);
    return atomic_load_explicit(&blocked, memory_order_relaxed) && since && now > since && now - since >= MENU_NS;
}

int uit_md_blocked(void) { return atomic_load_explicit(&blocked, memory_order_relaxed); }

static void note(const char *what) {   // a few lines in the log as play reaches each path
    static atomic_int lines;
    if (atomic_fetch_add(&lines, 1) < 12) fprintf(stderr, "[totk] [UIT 0510] mouse: %s\n", what);
}

// md_lock held
static Track *track(uint64_t object) {
    int oldest = 0;
    for (int i = 0; i < 16; i++) {
        if (tracks[i].object == object) return &tracks[i];
        if (tracks[i].seen < tracks[oldest].seen) oldest = i;
    }
    tracks[oldest] = (Track){.object = object};
    return &tracks[oldest];
}
// the camera's vertical offset (its blend weight at +0x88 against the offset at +0x10c) and the pitch it has now
static float pitch_offset(uint64_t object) { return (1.0f - rdf(object + 0x88)) * rdf(object + 0x10c); }
static void settle(Track *t) {
    t->pitch = uit_md_wrap(rdf(t->object + 0x108) + pitch_offset(t->object));
    t->hold = 1, t->resume = 0;
}

void uit_md_camera_input(Cpu *c) {
    uint32_t flags = (uint32_t)c->x[21];
    uint64_t now = runtime_now_ns();
    active_object = 0;
    int is_blocked = flags & 1;
    if (is_blocked && !atomic_exchange(&blocked, 1)) atomic_store(&blocked_since, now);
    else if (!is_blocked) atomic_store(&blocked, 0);
    atomic_store_explicit(&last_step, now, memory_order_release);
    atomic_store_explicit(&ever_stepped, 1, memory_order_relaxed);
    int hooked = atomic_exchange(&step_hooked, 0);
    int was = atomic_load(&unhooked);
    int now_unhooked = hooked ? 0 : (was >= UNHOOKED_STEPS ? was : was + 1);
    atomic_store(&unhooked, now_unhooked);
    int direct = uit_md_direct();
    if (direct && (was >= UNHOOKED_STEPS) != (now_unhooked >= UNHOOKED_STEPS))
        note(now_unhooked >= UNHOOKED_STEPS ? "a camera the direct path does not reach: the mouse moves the right stick"
                                            : "the free camera: the mouse turns it directly");
    int pick = atomic_load_explicit(&picker, memory_order_relaxed), hand = hand_active(now);
    Sample next = {.object = c->x[20], .when = now, .enabled = !is_blocked && !pick};
    next.pad[0] = vreg(c, 9) * ((flags & 2) ? -1.0f : 1.0f);
    next.pad[1] = vreg(c, 10) * ((flags & 4) ? -1.0f : 1.0f);
    static UitMdShake shake;
    static int last_side;
    int side = 0;
    if (direct && now_unhooked < UNHOOKED_STEPS && !pick) {
        double dx, dy;
        uit_md_take(now, &dx, &dy);
        double sens = atomic_load(&md_sens), aim = atomic_load(&md_aim);
        if (aim > 0 && (atomic_load_explicit(&buttons_held, memory_order_relaxed) & BTN_ZR)) sens *= aim;   // the bow drawn
        int inv = atomic_load(&md_invert);
        if ((next.enabled || hand) && (dx != 0 || dy != 0)) {
            if (next.enabled) {
                uit_md_angles(dx, dy, sens, flags, inv, next.angle);
                next.moved = next.angle[0] != 0 || next.angle[1] != 0;
                if (next.moved) active_object = next.object;
            }
            uit_md_hand(dx, dy, sens, frame_ratio(), flags, inv, next.hand);
        }
        if (hand) side = uit_md_shake_step(&shake, (float)(dx * UIT_MD_DEG_PER_COUNT * sens), now);
        else shake = (UitMdShake){0};
        if (side) {
            static atomic_int logged;
            if (!atomic_exchange(&logged, 1)) note("a shake while Ultrahand holds something swings the right stick");
        }
    } else shake = (UitMdShake){0};
    atomic_store_explicit(&shake_side, side, memory_order_relaxed);
    // the swing is the mouse's own motion, which turns the cameras in degrees already: they take the stick's x as 0
    // while it swings (this step's stick may still carry the last step's side)
    if (side || last_side) next.pad[0] = 0, next.swing = 1;
    last_side = side;
    pthread_mutex_lock(&md_lock);
    next.generation = sample.generation + 1;
    sample = next;
    pthread_mutex_unlock(&md_lock);
}

void uit_md_camera_activity(Cpu *c) {
    if (active_object && active_object == c->x[20]) c->x[8] = (((uint32_t)c->x[8]) | 0x11u) & ~0x28u;
    active_object = 0;
}

void uit_md_orbit_begin(Cpu *c) {
    uint64_t object = c->x[0];
    pending.object = 0;
    atomic_store(&step_hooked, 1);
    if (!object) return;
    pthread_mutex_lock(&md_lock);
    Sample m = sample;
    Track *t = track(object);
    if (!uit_md_direct()) { t->hold = t->resume = 0; pthread_mutex_unlock(&md_lock); return; }
    pthread_mutex_unlock(&md_lock);
    uint64_t input = rd64(object + 0x20);
    if (!input || m.object != input || !m.enabled) return;
    uint64_t held = rd64(input + 0x148);
    uint8_t override = rd8(input + 0x15c);
    uint64_t now = runtime_now_ns();
    pthread_mutex_lock(&md_lock);
    t = track(object);
    if (t->input != input) t->hold = t->resume = 0;
    if (m.pad[1] != 0) t->hold = t->resume = 0;                  // a controller's vertical input: the game's pitch
    else if ((held & 0x20) || (override & 0x40)) {               // the game aims or locks on: let go, settle after
        if (t->hold) t->hold = 0, t->resume = 1;
    } else if (t->resume || (t->hold && now - t->seen > HOLD_STALE_NS)) settle(t);
    t->seen = now;
    int take = m.moved || t->hold;
    if (take) t->input = input;
    pthread_mutex_unlock(&md_lock);
    if (m.swing) wrf(input + 0x420, 0.0f);   // a shake swings the stick for Ultrahand, not the camera
    if (take) pending.object = object, pending.s = m;
}

void uit_md_orbit_state(Cpu *c) {
    if ((uint32_t)c->x[10] != 4 || !uit_md_direct()) return;
    uint64_t object = c->x[20];
    if (!object || rd32(object + 0x188)) return;
    uint64_t now = runtime_now_ns();
    uint64_t input = rd64(object + 0x20);
    pthread_mutex_lock(&md_lock);
    Sample m = sample;
    pthread_mutex_unlock(&md_lock);
    if (!input || m.object != input || !m.enabled || now - m.when >= UIT_MD_FRESH_NS || m.pad[0] != 0 || m.pad[1] != 0)
        return;
    if (atomic_load_explicit(&buttons_held, memory_order_relaxed) & (BTN_ZR | BTN_R)) return;
    uint64_t held = rd64(input + 0x148);
    uint8_t override = rd8(input + 0x15c);
    pthread_mutex_lock(&md_lock);
    Track *t = track(object);
    int owned = t->input == input && t->hold;
    pthread_mutex_unlock(&md_lock);
    if (owned && !(held & 0x20) && !(override & 0x40)) {
        c->x[10] = 3;
        static atomic_int logged;
        if (!atomic_exchange(&logged, 1)) note("the free camera keeps the game's own distance easing");
    }
}

void uit_md_orbit_angles(Cpu *c) {
    uint64_t object = c->x[20];
    if (!object || pending.object != object) return;
    Sample m = pending.s;
    pending.object = 0;
    uint64_t now = runtime_now_ns();
    uint64_t pitch_at = c->sp + 0x44, yaw_at = c->sp + 0x48;
    float yaw_d = m.angle[0], pitch_d = m.angle[1];
    pthread_mutex_lock(&md_lock);
    Track *t = track(object);
    int fresh = now - m.when < UIT_MD_FRESH_NS && t->generation != m.generation;   // each sample turns a camera once
    if (fresh) t->generation = m.generation;
    else yaw_d = pitch_d = 0;
    if (t->hold || yaw_d != 0 || pitch_d != 0) {
        float base = t->hold ? t->pitch : rdf(pitch_at);
        float p = uit_md_pitch(base, pitch_d, rdf(object + 0xf8), rdf(object + 0xfc));
        wrf(pitch_at, p);
        wrf(yaw_at, uit_md_wrap(rdf(yaw_at) + yaw_d));
        wrf(object + 0x108, uit_md_wrap(p - pitch_offset(object)));
        wrf(object + 0x120, uit_md_wrap(rdf(object + 0x120) + yaw_d));
        t->pitch = p, t->input = m.object, t->hold = 1;
        static atomic_int logged;
        if (!atomic_exchange(&logged, 1)) {
            char line[96];
            snprintf(line, sizeof line, "the free camera turns directly, %.3f degrees per count at sensitivity 1",
                     UIT_MD_DEG_PER_COUNT);
            note(line);
        }
    }
    pthread_mutex_unlock(&md_lock);
}

void uit_md_hand_input(Cpu *c) {
    atomic_store_explicit(&hand_step, runtime_now_ns(), memory_order_release);
    atomic_store(&step_hooked, 1);
    if (!uit_md_direct()) return;
    static _Thread_local uint64_t object, generation;
    pthread_mutex_lock(&md_lock);
    Sample m = sample;
    pthread_mutex_unlock(&md_lock);
    if (m.generation == generation && object == c->x[19]) return;   // a sample moves the held object once
    object = c->x[19], generation = m.generation;
    if (m.hand[0] == 0 && m.hand[1] == 0) return;
    wrf(c->sp + 0x60, rdf(c->sp + 0x60) + m.hand[0]);
    float y = vreg(c, 15) + m.hand[1];
    uint32_t bits;
    memcpy(&bits, &y, 4);
    c->v[15] = bits;   // a 32-bit value in a vector register: the rest is zero
    static atomic_int logged;
    if (!atomic_exchange(&logged, 1)) note("Ultrahand moves the held object with the mouse");
}

// ---- the other cameras' loads (mouse_direct_sites.h)
enum { MD_AIM, MD_SCOPE, MD_ABILITY, MD_HORSE, MD_FINDER, MD_WAKEBOARD, MD_SHIELD, MD_WATERFALL, MD_TAIL, MD_LOCKON,
       MD_LOCKON_AIM, MD_TALK, MD_TALK_MANUAL, MD_MODES };
enum { ROLE_STICK, ROLE_BASE, ROLE_BASE_KEEP, ROLE_TEST };
enum { MD_EPS = 1, MD_LIMIT = 2, MD_NOT_OFFSET = 4 };
typedef struct { uint32_t offset, word; uint8_t mode, axis, role, input_reg, flags; } Site;
static const Site sites[] = {
#define MD_HOOK(o, w, f)
#define MD_SITE(o, w, m, a, r, n, f) {o, w, m, a, r, n, f},
#include "mouse_direct_sites.h"
#undef MD_HOOK
#undef MD_SITE
};
static const char *const mode_names[MD_MODES] = {
    "aiming", "the scope", "the abilities", "the horse", "the Purah Pad camera", "the Zonai boards", "shield surfing",
    "waterfall climbing", "wall climbing", "lock-on", "the bow while locked on", "conversations", "conversations"};
int uit_md_site_count(void) { return (int)(sizeof sites / sizeof sites[0]); }
uint32_t uit_md_site_offset(int n) { return n >= 0 && n < uit_md_site_count() ? sites[n].offset : 0; }

// The degrees a stick load left for its base load (this thread; per mode and axis, for one camera object)
static _Thread_local struct { uint64_t object, generation; float degrees; } leave[MD_MODES * 2];
static struct { uint64_t object, generation[2]; } taken[16];   // md_lock: a sample turns each camera once an axis
static int take_once(uint64_t object, int axis, uint64_t generation) {
    int slot = 0;
    for (int i = 0; i < 16; i++) {
        if (taken[i].object == object) { slot = i; goto found; }
        if (taken[i].generation[0] + taken[i].generation[1] < taken[slot].generation[0] + taken[slot].generation[1]) slot = i;
    }
    taken[slot].object = object, taken[slot].generation[0] = taken[slot].generation[1] = 0;
found:;
    int fresh = taken[slot].generation[axis] != generation;
    taken[slot].generation[axis] = generation;
    return fresh;
}

static float load_reg(const Cpu *c, uint32_t word, int general) {
    float f;
    if (general) { uint32_t b = (uint32_t)c->x[word & 31]; memcpy(&f, &b, 4); }
    else memcpy(&f, &c->v[word & 31], 4);
    return f;
}
static void store_reg(Cpu *c, uint32_t word, int general, float f) {
    uint32_t b;
    memcpy(&b, &f, 4);
    if (general) c->x[word & 31] = b;   // a 32-bit load clears the upper half
    else c->v[word & 31] = b;           // and the rest of the vector register
}

void uit_md_load(Cpu *c, int n) {
    if (n < 0 || n >= uit_md_site_count() || !uit_md_direct()) return;
    const Site *s = &sites[n];
    int general = (s->word & 0x04000000u) == 0;   // ldr / ldur w (not the SIMD&FP form)
    int pair = s->mode * 2 + s->axis;
    uint64_t object = c->x[19], now = runtime_now_ns();
    if (s->role == ROLE_BASE || s->role == ROLE_BASE_KEEP) {
        if (leave[pair].object != object) return;
        if (s->role == ROLE_BASE) leave[pair].object = 0;
        float d = leave[pair].degrees;
        if (d != 0) {   // + 0 would turn a -0 the game loaded into +0
            store_reg(c, s->word, general, load_reg(c, s->word, general) + d);
            static atomic_int logged[MD_MODES];
            if (!atomic_exchange(&logged[s->mode], 1)) {
                char line[96];
                snprintf(line, sizeof line, "%s turns directly with the mouse", mode_names[s->mode]);
                note(line);
            }
        }
        return;
    }
    uint64_t input = c->x[s->input_reg];
    if (s->role == ROLE_STICK) leave[pair].object = 0;
    if ((s->flags & MD_NOT_OFFSET) && input && (rd32(input + 0x15c) & 0x100)) return;   // Recall's cursor: the stick's
    pthread_mutex_lock(&md_lock);
    Sample m = sample;
    pthread_mutex_unlock(&md_lock);
    if (s->role == ROLE_STICK) atomic_store(&step_hooked, 1);
    if (m.object != input || !m.enabled || now - m.when >= UIT_MD_FRESH_NS) return;
    float f = load_reg(c, s->word, general);
    if (s->axis == 0 && m.swing && s->role == ROLE_STICK) store_reg(c, s->word, general, f = 0.0f);
    if (!m.moved) return;
    float deg = m.angle[s->axis];
    // A load the game also tests for input: the controller at rest and the mouse moving read as a push too small to
    // turn anything, the way the mouse moves (a stick to the right turns the yaw down, up turns the pitch down)
    if ((s->role == ROLE_TEST || (s->flags & MD_EPS)) && f == 0 && deg != 0)
        store_reg(c, s->word, general, deg > 0 ? -1e-12f : 1e-12f);
    if (s->role != ROLE_STICK) return;
    pthread_mutex_lock(&md_lock);
    if (deg == 0 || !take_once(object, s->axis, m.generation)) deg = 0;
    pthread_mutex_unlock(&md_lock);
    if ((s->flags & MD_LIMIT) && deg != 0)
        deg = uit_md_limit(deg, rdf(object + 0x160), rdf(object + 0x1ac), rdf(object + 0x1b0));
    leave[pair].object = object, leave[pair].generation = m.generation, leave[pair].degrees = deg;
}
