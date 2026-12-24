// [UIT 0585] Photo mode's camera: how it moves, turns and zooms. Plain numbers, no game and no window
// (tools/tests/test_photo.c). The game's world: x east, y up, z south, metres. A camera is what the game's own camera
// code takes: where it is (at), what it looks at and which way is up.
#pragma once
#include <math.h>

#define UIT_PHOTO_REACH 80.0      // metres from where it started: further out the game has not loaded the world
#define UIT_PHOTO_FAST 4.0
#define UIT_PHOTO_ZOOM_MIN 0.15f  // of the game's own view angle
#define UIT_PHOTO_ZOOM_MAX 1.6f

typedef struct { double x, y, z; } UitV3;
typedef struct {
    UitV3 pos, home;              // now, and where it started
    double yaw, pitch, roll;      // radians: yaw 0 looks north (-z), growing to the right; pitch up is positive
    double zoom;                  // 1 = the game's view angle; smaller is closer
} UitPhotoCam;
// what the player holds, -1 .. 1 each (mouse look comes apart, as radians)
typedef struct { double side, ahead, up, turn, tilt, roll, zoom; double look_yaw, look_pitch; int fast; double speed; } UitPhotoIn;

static inline double uph_clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline double uph_wrap(double a) { while (a > M_PI) a -= 2 * M_PI; while (a < -M_PI) a += 2 * M_PI; return a; }
// Two opposite buttons: 1, -1, or 0 for none or both
static inline int uph_two(unsigned bits, int plus, int minus) { return (int)(bits >> plus & 1) - (int)(bits >> minus & 1); }
static inline int uph_ok(UitV3 v) { return isfinite(v.x) && isfinite(v.y) && isfinite(v.z) && fabs(v.x) < 1e5 && fabs(v.y) < 1e5 && fabs(v.z) < 1e5; }

// The camera the game has now. 0: not usable numbers.
static inline int uph_start(UitPhotoCam *c, UitV3 at, UitV3 target) {
    UitV3 d = {target.x - at.x, target.y - at.y, target.z - at.z};
    double flat = sqrt(d.x * d.x + d.z * d.z), len = sqrt(flat * flat + d.y * d.y);
    if (!uph_ok(at) || !uph_ok(target) || len < 1e-6) return 0;
    c->pos = c->home = at;
    c->yaw = flat < 1e-6 ? 0 : atan2(d.x, -d.z);
    c->pitch = uph_clamp(atan2(d.y, flat), -1.5, 1.5);
    c->roll = 0, c->zoom = 1;
    return 1;
}
static inline UitV3 uph_forward(const UitPhotoCam *c) {
    double p = cos(c->pitch);
    return (UitV3){sin(c->yaw) * p, sin(c->pitch), -cos(c->yaw) * p};
}
static inline UitV3 uph_right(const UitPhotoCam *c) { return (UitV3){cos(c->yaw), 0, sin(c->yaw)}; }
static inline UitV3 uph_cross(UitV3 a, UitV3 b) { return (UitV3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static inline UitV3 uph_up(const UitPhotoCam *c) {   // with its tilt to the side
    UitV3 r = uph_right(c), u = uph_cross(r, uph_forward(c));
    double k = cos(c->roll), s = sin(c->roll);
    return (UitV3){u.x * k + r.x * s, u.y * k + r.y * s, u.z * k + r.z * s};
}
static inline void uph_step(UitPhotoCam *c, const UitPhotoIn *in, double dt) {
    dt = uph_clamp(dt, 0, 0.1);
    double turn = 1.9 * c->zoom, v = (in->speed > 0 ? in->speed : 5.0) * (in->fast ? UIT_PHOTO_FAST : 1) * dt;   // zoomed in: turns slower, as the picture shows more
    c->yaw = uph_wrap(c->yaw + in->turn * turn * dt + in->look_yaw * c->zoom);
    c->pitch = uph_clamp(c->pitch + in->tilt * turn * dt + in->look_pitch * c->zoom, -1.5, 1.5);
    c->roll = uph_wrap(c->roll + in->roll * 0.9 * dt);
    c->zoom = uph_clamp(c->zoom * exp(-in->zoom * 0.9 * dt), UIT_PHOTO_ZOOM_MIN, UIT_PHOTO_ZOOM_MAX);
    UitV3 f = uph_forward(c), r = uph_right(c), n = c->pos;
    n.x += (f.x * in->ahead + r.x * in->side) * v;
    n.y += (f.y * in->ahead + in->up) * v;
    n.z += (f.z * in->ahead + r.z * in->side) * v;
    UitV3 d = {n.x - c->home.x, n.y - c->home.y, n.z - c->home.z};
    double len = sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (len > UIT_PHOTO_REACH) {   // slides along the edge
        double k = UIT_PHOTO_REACH / len;
        n = (UitV3){c->home.x + d.x * k, c->home.y + d.y * k, c->home.z + d.z * k};
    }
    if (uph_ok(n)) c->pos = n;
}
static inline void uph_reset(UitPhotoCam *c, const UitPhotoCam *first) { *c = *first; }
