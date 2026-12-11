// [UIT 0510] The direct mouse camera's arithmetic (mouse_direct.c), portable and header only, so
// tools/tests/test_mouse_direct.c can check it without the game.
//
// The idea (from totk-pc-recomp's direct mouse mode, MIT; rewritten here): the mouse never becomes a stick value for the
// main camera. The game's free camera turns by what the mouse moved, in degrees, the same on both axes and at any
// frame rate: no stick dead zone, no response curve, no top speed, no smoothing of ours. A count is DEG_PER_COUNT
// degrees at sensitivity 1 (about 14 cm for a full turn at 800 DPI).
//
// The wheels: while the ability wheel (L) or a quick-select strip (d-pad left, up or right) is held, the mouse picks
// from it as the right stick would: on the wheel it moves a point around the wheel's centre (uit_md_radial), on a
// strip each step of movement is one tilt of the stick (uit_md_row).
#pragma once
#include <math.h>
#include <stdint.h>

#define UIT_MD_DEG_PER_COUNT 0.08     // degrees per mouse count at sensitivity 1
#define UIT_MD_PITCH_LIMIT 89.9f      // the free camera's pitch never goes past this, whatever the game's limits read
#define UIT_MD_FRESH_NS 150000000ull  // a camera sample older than this is not used (a pause, a hitch, loading)
#define UIT_MD_RADIAL_COUNTS 200.0    // counts (at sensitivity 1) from the wheel's centre to its edge
#define UIT_MD_ROW_STEP 32.0f         // counts (at sensitivity 1) for one step along a strip
#define UIT_MD_ROW_PULSE_NS 32000000ull   // one step: the stick tilted this long, then centred this long

// Mouse counts (x right, y down, as the mouse reports them) to the free camera's yaw and pitch change in degrees.
// The game's own "invert" options (flags bit 1: x, bit 2: y) and the launcher's Invert up and down both apply.
// yaw > 0 turns left (the camera's yaw grows to the left), pitch > 0 looks down, as the camera keeps them.
static inline void uit_md_angles(double dx, double dy, double sens, uint32_t flags, int invert_y, float out[2]) {
    if (!(sens > 0) || !(dx == dx) || !(dy == dy)) { out[0] = out[1] = 0; return; }
    double k = UIT_MD_DEG_PER_COUNT * sens;
    out[0] = (float)(-dx * k * ((flags & 2) ? -1 : 1));
    out[1] = (float)(dy * k * ((flags & 4) ? -1 : 1) * (invert_y ? -1 : 1));
}

// The new pitch: the base the mouse holds (or the camera's) plus the change, inside the camera's limits. Limits that
// make no sense (not finite, crossed) count as the widest ones.
static inline float uit_md_pitch(float base, float delta, float low, float high) {
    if (!isfinite(low) || !isfinite(high) || low >= high) low = -UIT_MD_PITCH_LIMIT, high = UIT_MD_PITCH_LIMIT;
    if (low < -UIT_MD_PITCH_LIMIT) low = -UIT_MD_PITCH_LIMIT;
    if (high > UIT_MD_PITCH_LIMIT) high = UIT_MD_PITCH_LIMIT;
    float p = base + delta;
    if (!isfinite(p)) p = base;
    return p < low ? low : p > high ? high : p;
}

static inline float uit_md_wrap(float a) { return isfinite(a) ? remainderf(a, 360.0f) : 0.0f; }

// The wheel: the point moves with the mouse and stays inside the unit circle; out is the stick (y up), +-32767.
static inline void uit_md_radial(double dx, double dy, double sens, float point[2], int32_t out[2]) {
    if (!(sens > 0)) { point[0] = point[1] = 0; out[0] = out[1] = 0; return; }
    point[0] += (float)(dx * sens / UIT_MD_RADIAL_COUNTS);
    point[1] -= (float)(dy * sens / UIT_MD_RADIAL_COUNTS);
    float len = sqrtf(point[0] * point[0] + point[1] * point[1]);
    if (len > 1.0f) point[0] /= len, point[1] /= len;
    if (!isfinite(point[0]) || !isfinite(point[1])) point[0] = point[1] = 0;
    out[0] = (int32_t)lrintf(point[0] * 32767.0f);
    out[1] = (int32_t)lrintf(point[1] * 32767.0f);
}

typedef struct { float distance; int dir; uint64_t pulse_until, rest_until; } UitMdRow;

// A strip: one full tilt left or right for each UIT_MD_ROW_STEP counts moved, each tilt held UIT_MD_ROW_PULSE_NS and
// followed by as long centred, so the game reads every step once. Turning back drops what was left of the other way;
// a fast swipe queues at most two steps; a mouse at rest never starts a step.
static inline int32_t uit_md_row(UitMdRow *r, double dx, double sens, uint64_t now) {
    if (!(sens > 0)) { *r = (UitMdRow){0}; return 0; }
    if (dx != 0) {
        if ((dx < 0 && r->distance > 0) || (dx > 0 && r->distance < 0)) r->distance = 0;
        float d = r->distance + (float)(dx * sens), lim = 2 * UIT_MD_ROW_STEP;
        r->distance = d > lim ? lim : d < -lim ? -lim : d;
    }
    if (r->dir) {
        if (now < r->pulse_until && (dx == 0 || (dx > 0 ? 1 : -1) == r->dir)) return r->dir * 32767;
        r->dir = 0;
        r->rest_until = now + UIT_MD_ROW_PULSE_NS;
        return 0;
    }
    if (now < r->rest_until || fabsf(r->distance) < UIT_MD_ROW_STEP) return 0;
    r->dir = r->distance > 0 ? 1 : -1;
    r->distance = fmodf(r->distance, UIT_MD_ROW_STEP);
    r->pulse_until = now + UIT_MD_ROW_PULSE_NS;
    return r->dir * 32767;
}

// Which picker the held buttons open (Switch button bits): 1 the ability wheel (L), 2 a quick-select strip (d-pad left,
// up or right), 0 none.
#define UIT_MD_BTN_L 64u
#define UIT_MD_BTN_LEFT 4096u
#define UIT_MD_BTN_UP 8192u
#define UIT_MD_BTN_RIGHT 16384u
static inline int uit_md_picker(uint64_t buttons) {
    if (buttons & UIT_MD_BTN_L) return 1;
    if (buttons & (UIT_MD_BTN_LEFT | UIT_MD_BTN_UP | UIT_MD_BTN_RIGHT)) return 2;
    return 0;
}

// Ultrahand: a shake of the mouse. The game pulls a fused part off when the right stick swings left and right a few
// times; with the direct camera the mouse no longer moves that stick. Once the mouse swings at least
// UIT_MD_SHAKE_DEG (of camera turn) each way and changes direction UIT_MD_SHAKE_TURNS times within UIT_MD_SHAKE_WINDOW_NS,
// the stick follows it: full tilt the way the mouse moves, each side held at least UIT_MD_SHAKE_SIDE_NS so the game
// reads it, centred while the mouse rests, and over after UIT_MD_SHAKE_IDLE_NS without motion. Turning a held object
// back and forth at an ordinary pace is slower than the window and never counts.
#define UIT_MD_SHAKE_DEG 10.0f
#define UIT_MD_SHAKE_TURNS 2
#define UIT_MD_SHAKE_WINDOW_NS 350000000ull
#define UIT_MD_SHAKE_SIDE_NS 66666667ull
#define UIT_MD_SHAKE_IDLE_NS 150000000ull
typedef struct { int dir, turns, side; float swing; uint64_t first, side_at, moved; } UitMdShake;
// deg: this step's sideways motion in degrees. Returns the stick's side now: -1, +1, or 0.
static inline int uit_md_shake_step(UitMdShake *s, float deg, uint64_t now) {
    int on = s->turns >= UIT_MD_SHAKE_TURNS;
    if (!on && s->turns && now - s->first > UIT_MD_SHAKE_WINDOW_NS) s->turns = 0;   // too slow: start again
    if (deg != 0) {
        int d = deg > 0 ? 1 : -1;
        s->moved = now;
        if (d == s->dir) s->swing += fabsf(deg);
        else {
            if (on || (s->dir && s->swing >= UIT_MD_SHAKE_DEG)) {
                if (!s->turns) s->first = now;
                s->turns++;
            } else s->turns = 0;
            s->dir = d, s->swing = fabsf(deg);
        }
        on = s->turns >= UIT_MD_SHAKE_TURNS;
    } else if (on && now - s->moved >= UIT_MD_SHAKE_IDLE_NS) {
        *s = (UitMdShake){0};
        return 0;
    }
    if (!on) return 0;
    if (s->side && now - s->side_at < UIT_MD_SHAKE_SIDE_NS) return s->side;
    int want = deg != 0 ? s->dir : 0;
    if (want != s->side) s->side = want, s->side_at = now;
    return s->side;
}

// Ultrahand's held object moves by its own input after its curves: UIT_MD_HAND_PER_COUNT a count at sensitivity 1,
// over the game's 30 Hz frame ratio (so the same hand movement moves it as far at any frame rate), at most
// UIT_MD_HAND_MAX full tilts a step
#define UIT_MD_HAND_PER_COUNT 0.01
#define UIT_MD_HAND_MAX 3.0f
static inline void uit_md_hand(double dx, double dy, double sens, double ratio, uint32_t flags, int invert_y, float out[2]) {
    out[0] = out[1] = 0;
    if (!(sens > 0) || !(ratio > 0) || !isfinite(ratio)) return;
    double k = UIT_MD_HAND_PER_COUNT * sens / ratio;
    double x = dx * k * ((flags & 2) ? -1 : 1), y = -dy * k * ((flags & 4) ? -1 : 1) * (invert_y ? -1 : 1);
    out[0] = (float)(x > UIT_MD_HAND_MAX ? UIT_MD_HAND_MAX : x < -UIT_MD_HAND_MAX ? -UIT_MD_HAND_MAX : x);
    out[1] = (float)(y > UIT_MD_HAND_MAX ? UIT_MD_HAND_MAX : y < -UIT_MD_HAND_MAX ? -UIT_MD_HAND_MAX : y);
}

// A camera mode's stick load (mouse_direct_sites.h MD_LIMIT): degrees that would take the pitch past its limits are cut
// at the limit (the limits may come in either order)
static inline float uit_md_limit(float degrees, float pitch, float lo, float hi) {
    if (!isfinite(pitch) || !isfinite(lo) || !isfinite(hi)) return degrees;
    if (lo > hi) { float t = lo; lo = hi; hi = t; }
    float want = pitch + degrees, kept = want < lo ? lo : want > hi ? hi : want;
    return kept - pitch;
}
