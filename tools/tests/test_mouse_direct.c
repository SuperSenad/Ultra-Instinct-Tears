// [UIT 0510] src/host/mouse_direct.c and mouse_direct_math.h: the direct mouse camera on a made-up camera (guest
// addresses are host addresses, so the "game" objects are plain buffers here).
//   clang -O1 -Wall -Isrc/host tools/tests/test_mouse_direct.c src/host/mouse_direct.c -lm -lpthread -o /tmp/md && /tmp/md
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mouse_direct.h"
#include "mouse_direct_math.h"
#include "../runtime/cpu.h"

const int main_mouse_direct_patch = 1;
float totk_frame_step[4] = {1, 1.0f / 30, 2, 0};
static int realtime;
int totk_fps_realtime(void) { return realtime; }
static uint64_t now_ns = 1000000000ull;
uint64_t runtime_now_ns(void) { return now_ns; }
int uit_md_site_count(void);
uint32_t uit_md_site_offset(int n);

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
static int near(double a, double b) { return fabs(a - b) < 1e-4; }

static unsigned char input[0x800], object[0x400], stack[0x200], hand_stack[0x100], aimobj[0x400];
#define AT(p, o) ((uint64_t)(uintptr_t)((p) + (o)))
static float getf(unsigned char *p, int o) { float f; memcpy(&f, p + o, 4); return f; }
static void setf(unsigned char *p, int o, float f) { memcpy(p + o, &f, 4); }
static void setv(Cpu *c, int n, float f) { uint32_t b; memcpy(&b, &f, 4); c->v[n] = b; }
static float getv(Cpu *c, int n) { float f; memcpy(&f, &c->v[n], 4); return f; }

static void step_input(uint32_t flags, float sx, float sy) {   // the camera input update, as the game runs it
    Cpu c = {0};
    c.x[20] = AT(input, 0), c.x[21] = flags;
    setv(&c, 9, sx), setv(&c, 10, sy);
    uit_md_camera_input(&c);
    setf(input, 0x420, sx), setf(input, 0x424, sy);   // the instruction after the hook
}
static uint64_t step_activity(uint64_t flags) {
    Cpu c = {0};
    c.x[20] = AT(input, 0), c.x[8] = flags;
    uit_md_camera_activity(&c);
    return c.x[8];
}
static void step_orbit(float *pitch, float *yaw) {   // free camera begin, then its final angles
    Cpu c = {0};
    c.x[0] = AT(object, 0);
    uit_md_orbit_begin(&c);
    c.x[20] = AT(object, 0), c.sp = AT(stack, 0);
    setf(stack, 0x44, *pitch), setf(stack, 0x48, *yaw);
    uit_md_orbit_angles(&c);
    *pitch = getf(stack, 0x44), *yaw = getf(stack, 0x48);
}
static void frame(void) { now_ns += 16666667ull; }

// site n of mouse_direct_sites.h, by its offset
static int site(uint32_t off) {
    for (int i = 0; i < uit_md_site_count(); i++) if (uit_md_site_offset(i) == off) return i;
    return -1;
}

int main(void) {
    // ---- the arithmetic
    float a[2];
    uit_md_angles(100, 0, 1, 0, 0, a);
    CHECK(near(a[0], -8) && a[1] == 0);   // 100 counts right: the yaw 8 degrees to the right (it grows to the left)
    uit_md_angles(0, 50, 2, 0, 0, a);
    CHECK(near(a[1], 8));                 // down 50 counts at 2: the pitch 8 degrees down
    uit_md_angles(10, 10, 1, 2 | 4, 0, a);
    CHECK(near(a[0], 0.8) && near(a[1], -0.8));   // the game's own invert options
    uit_md_angles(0, 10, 1, 0, 1, a);
    CHECK(near(a[1], -0.8));                       // Invert up and down
    uit_md_angles(1, 1, 0, 0, 0, a);
    CHECK(a[0] == 0 && a[1] == 0);
    CHECK(near(uit_md_pitch(80, 20, -60, 70), 70) && near(uit_md_pitch(0, -95, NAN, 10), -89.9f) &&
          near(uit_md_pitch(0, 5, 10, -10), 5));
    CHECK(near(uit_md_wrap(370), 10) && near(uit_md_wrap(-190), 170));
    CHECK(near(uit_md_limit(10, 50, 60, -20), 10) && near(uit_md_limit(20, 50, -20, 60), 10));
    // the same distance turns the same at any frame rate: no frame time in it at all
    double total30 = 0, total144 = 0;
    for (int i = 0; i < 30; i++) { uit_md_angles(800.0 / 30, 0, 1, 0, 0, a); total30 += a[0]; }
    for (int i = 0; i < 144; i++) { uit_md_angles(800.0 / 144, 0, 1, 0, 0, a); total144 += a[0]; }
    CHECK(near(total30, total144) && near(total30, -64));
    // the wheel: the point stays where the mouse left it, inside the circle
    float pt[2] = {0, 0};
    int32_t st[2];
    uit_md_radial(100, 0, 1, pt, st);
    CHECK(st[0] == 16384 && st[1] == 0);   // half way to the edge
    uit_md_radial(0, 0, 1, pt, st);
    CHECK(st[0] > 16000 && st[1] == 0);   // no snap back to the centre
    uit_md_radial(1000, -1000, 1, pt, st);
    CHECK(sqrt((double)st[0] * st[0] + (double)st[1] * st[1]) <= 32768 && st[1] > 0);   // up is +y
    // a strip: one step per 32 counts, each read once, never a step from a mouse at rest
    UitMdRow row = {0};
    uint64_t t = 0;
    CHECK(uit_md_row(&row, 20, 1, t) == 0);
    CHECK(uit_md_row(&row, 20, 1, t += 1000000) == 32767);   // 40 counts: one step
    CHECK(uit_md_row(&row, 0, 1, t += 10000000) == 32767);   // held
    CHECK(uit_md_row(&row, 0, 1, t += 30000000) == 0);       // then centred
    CHECK(uit_md_row(&row, 0, 1, t += 40000000) == 0);       // 8 counts left over: no step
    int steps = 0, was = 0;
    for (int i = 0; i < 200; i++) { int v = uit_md_row(&row, 10, 1, t += 4000000) != 0; steps += v && !was; was = v; }
    CHECK(steps >= 10 && steps <= 13);   // 2000 counts in 0.8 s: as many steps as the pulses allow, never more
    CHECK(uit_md_picker(64) == 1 && uit_md_picker(4096) == 2 && uit_md_picker(8192 | 512) == 2 && uit_md_picker(1) == 0);
    // Ultrahand: per count over the frame ratio, capped
    float h[2];
    uit_md_hand(100, -50, 1, 1, 0, 0, h);
    CHECK(near(h[0], 1) && near(h[1], 0.5));
    uit_md_hand(100, 0, 1, 0.5, 0, 0, h);
    CHECK(near(h[0], 2));
    uit_md_hand(10000, 0, 1, 1, 0, 0, h);
    CHECK(near(h[0], UIT_MD_HAND_MAX));
    // the shake: two quick changes of direction of 10 degrees or more
    UitMdShake sh = {0};
    uint64_t ts = 0;
    CHECK(uit_md_shake_step(&sh, 12, ts) == 0);
    CHECK(uit_md_shake_step(&sh, -12, ts += 50000000) == 0);
    int side = uit_md_shake_step(&sh, 12, ts += 50000000);
    CHECK(side == 1);
    CHECK(uit_md_shake_step(&sh, 0, ts += 200000000) == 0);   // over once the mouse rests
    UitMdShake slow = {0};
    ts = 0;
    for (int i = 0; i < 6; i++) CHECK(uit_md_shake_step(&slow, i & 1 ? -12 : 12, ts += 400000000) == 0);   // too slow

    // ---- the hooks
    memcpy(object + 0x20, &(uint64_t){AT(input, 0)}, 8);
    setf(object + 0, 0x88, 1.0f);   // no vertical offset
    setf(object, 0xf8, -80), setf(object, 0xfc, 80);
    uit_md_setup(1, 1, -1, 0);
    float pitch = 10, yaw = 0;
    CHECK(uit_md_stick_owns(now_ns));          // no camera step yet: the stick has the mouse
    step_input(0, 0, 0); step_orbit(&pitch, &yaw); frame();
    step_input(0, 0, 0); step_orbit(&pitch, &yaw); frame();
    CHECK(!uit_md_stick_owns(now_ns));         // the free camera runs: the stick gets nothing from the mouse
    double dx, dy;
    uit_md_take(now_ns, &dx, &dy);
    uit_md_add(50, 0); uit_md_add(50, 25);   // 100 right, 25 down this frame
    step_input(0, 0.25f, 0);
    CHECK(step_activity(0x28) == 0x11);       // a mouse step counts as input
    step_orbit(&pitch, &yaw);
    CHECK(near(yaw, -8) && near(pitch, 12));
    CHECK(near(getf(object, 0x120), -8) && near(getf(object, 0x108), 12));
    CHECK(near(getf(input, 0x420), 0.25f));   // the controller's stick is left as the game made it
    float p2 = pitch + 3, y2 = yaw;            // the camera's own easing would move it: the mouse's pitch is held
    frame(); step_input(0, 0, 0);
    CHECK(step_activity(0x28) == 0x28);       // no mouse: the flags are the game's
    step_orbit(&p2, &y2);
    CHECK(near(p2, 12) && near(y2, -8));
    // a controller's vertical input gives the pitch back to the game
    frame(); step_input(0, 0, 0.5f); p2 = 20; step_orbit(&p2, &y2);
    CHECK(near(p2, 20));
    // the pitch stays inside the camera's limits
    frame(); uit_md_add(0, 10000); step_input(0, 0, 0); p2 = 20; step_orbit(&p2, &y2);
    CHECK(near(p2, 80));
    // a menu has the camera (flags bit 0): the counts are dropped, nothing turns, and later nothing catches up
    frame(); uit_md_add(500, 0); step_input(1, 0, 0); y2 = 0; step_orbit(&p2, &y2);
    CHECK(near(y2, 0));
    CHECK(!uit_md_menu(now_ns));
    for (int i = 0; i < 40; i++) { frame(); step_input(1, 0, 0); }
    CHECK(uit_md_menu(now_ns));                // stopped long enough: the pointer may be shown
    frame(); step_input(0, 0, 0); y2 = 0; step_orbit(&p2, &y2);
    CHECK(near(y2, 0) && !uit_md_menu(now_ns));
    // a long pause (no camera step): counts gathered meanwhile are dropped
    uit_md_add(300, 0);
    now_ns += 2000000000ull;
    CHECK(uit_md_menu(now_ns));
    step_input(0, 0, 0); y2 = 0; step_orbit(&p2, &y2);
    CHECK(near(y2, 0));
    frame(); uit_md_add(10, 0); step_input(0, 0, 0); y2 = 0; step_orbit(&p2, &y2);
    CHECK(near(y2, -0.8));
    // the same sample never turns the camera twice (two angle calls in one step)
    {
        Cpu c = {0};
        frame(); uit_md_add(100, 0); step_input(0, 0, 0);
        c.x[0] = AT(object, 0); uit_md_orbit_begin(&c);
        c.x[20] = AT(object, 0), c.sp = AT(stack, 0);
        setf(stack, 0x48, 0); uit_md_orbit_angles(&c);
        CHECK(near(getf(stack, 0x48), -8));
        setf(stack, 0x48, 0); uit_md_orbit_angles(&c);   // no pending sample any more
        CHECK(near(getf(stack, 0x48), 0));
    }
    // the free camera state: manual orbit (4) becomes automatic distance (3) while the mouse holds the pitch
    {
        Cpu c = {0};
        frame(); step_input(0, 0, 0); p2 = 0; y2 = 0; step_orbit(&p2, &y2);   // held from above
        c.x[20] = AT(object, 0), c.x[10] = 4;
        uit_md_orbit_state(&c);
        CHECK(c.x[10] == 3);
        uit_md_set_buttons(512, 0);   // the bow drawn: the game's own state
        c.x[10] = 4; uit_md_orbit_state(&c);
        CHECK(c.x[10] == 4);
        uit_md_set_buttons(0, 0);
    }
    // the classic mode: the stick has the mouse, the camera nothing
    uit_md_setup(0, 1, -1, 0);
    CHECK(uit_md_stick_owns(now_ns));
    frame(); uit_md_add(100, 0); step_input(0, 0, 0); y2 = 0; step_orbit(&p2, &y2);
    CHECK(near(y2, 0));
    uit_md_take(now_ns, &dx, &dy);
    CHECK(near(dx, 100));                      // the counts were left for the stick, all of them
    uit_md_setup(1, 1, -1, 0);
    frame(); step_input(0, 0, 0); step_orbit(&p2, &y2);

    // ---- a camera without the free camera: two steps, then the stick has the mouse; counts go one way only
    frame(); step_input(0, 0, 0); frame(); step_input(0, 0, 0); frame(); step_input(0, 0, 0);
    CHECK(uit_md_stick_owns(now_ns));
    uit_md_add(40, 0); frame(); step_input(0, 0, 0);
    uit_md_take(now_ns, &dx, &dy);
    CHECK(near(dx, 40));
    // ---- the bow (Aiming): its stick load leaves the degrees, its yaw load gets them, once
    int sx = site(0x23bee2c), bx = site(0x23beeec), sy = site(0x23beb94), by = site(0x23bebc8);
    CHECK(uit_md_site_count() == 53 && sx >= 0 && bx >= 0 && sy >= 0 && by >= 0);
    {
        Cpu c = {0};
        c.x[19] = AT(aimobj, 0), c.x[22] = AT(input, 0);
        // a step of the bow camera marks the step as reached: the camera takes the counts again
        setv(&c, 1, 0); uit_md_load(&c, sx); frame(); step_input(0, 0, 0);
        setv(&c, 1, 0); uit_md_load(&c, sx); frame();
        uit_md_add(100, -25);
        step_input(0, 0, 0);
        CHECK(!uit_md_stick_owns(now_ns));
        setv(&c, 1, 0.0f); uit_md_load(&c, sy);    // stick y: the controller's (0), untouched
        CHECK(getv(&c, 1) == 0);
        setv(&c, 1, 30.0f); uit_md_load(&c, by);   // pitch target 30 + (-2)
        CHECK(near(getv(&c, 1), 28));
        setv(&c, 1, 0.1f); uit_md_load(&c, sx);
        CHECK(near(getv(&c, 1), 0.1f));             // the controller's part stays
        setv(&c, 1, 5.0f); uit_md_load(&c, bx);
        CHECK(near(getv(&c, 1), -3));               // yaw 5 - 8
        setv(&c, 1, 5.0f); uit_md_load(&c, bx);     // a base without its stick load: nothing
        CHECK(near(getv(&c, 1), 5));
        setv(&c, 1, 0.1f); uit_md_load(&c, sx);     // the same sample again: no second turn
        setv(&c, 1, 5.0f); uit_md_load(&c, bx);
        CHECK(near(getv(&c, 1), 5));
        // the bow drawn: the bow's own sensitivity
        uit_md_setup(1, 1, 0.5, 0);
        uit_md_set_buttons(512, 0);
        frame(); uit_md_add(100, 0); step_input(0, 0, 0);
        setv(&c, 1, 0); uit_md_load(&c, sx); setv(&c, 1, 0); uit_md_load(&c, bx);
        CHECK(near(getv(&c, 1), -4));
        uit_md_set_buttons(0, 0);
        uit_md_setup(1, 1, -1, 0);
    }
    // ---- an input test and a stick load that is also one: a moving mouse reads as a tiny push its way
    {
        Cpu c = {0};
        unsigned char lo[0x400] = {0};
        c.x[19] = AT(lo, 0), c.x[24] = AT(input, 0);
        frame(); uit_md_add(50, 0); step_input(0, 0, 0);
        setv(&c, 0, 0); uit_md_load(&c, site(0x23d756c));
        CHECK(getv(&c, 0) > 0 && getv(&c, 0) < 1e-9f);   // right: a push to the right
        c.x[23] = AT(input, 0);
        setv(&c, 11, 0); uit_md_load(&c, site(0x23c54d4));
        CHECK(getv(&c, 11) > 0 && getv(&c, 11) < 1e-9f);
        setv(&c, 11, 0.3f); uit_md_load(&c, site(0x23c54d4));
        CHECK(near(getv(&c, 11), 0.3f));                  // a real push stays
    }
    // ---- the scope's pitch stays inside its limits; Recall's cursor is the stick's
    {
        Cpu c = {0};
        unsigned char sc[0x400] = {0};
        setf(sc, 0x160, 50), setf(sc, 0x1ac, -60), setf(sc, 0x1b0, 55);
        c.x[19] = AT(sc, 0), c.x[23] = AT(input, 0);
        frame(); uit_md_add(0, 200); step_input(0, 0, 0);   // 16 degrees down
        setv(&c, 11, 0); uit_md_load(&c, site(0x23c0a1c));
        setv(&c, 0, 50); uit_md_load(&c, site(0x23c0b00));
        CHECK(near(getv(&c, 0), 55));
        uint32_t off = 0x100;
        memcpy(input + 0x15c, &off, 4);
        frame(); uit_md_add(0, 100); step_input(0, 0, 0);
        setv(&c, 14, 0); uit_md_load(&c, site(0x23d2ef4));
        setv(&c, 0, 1); uit_md_load(&c, site(0x23d3158));
        CHECK(near(getv(&c, 0), 1));
        off = 0;
        memcpy(input + 0x15c, &off, 4);
    }
    // ---- a W load (waterfall climbing's yaw, as bits)
    {
        Cpu c = {0};
        unsigned char wf[0x100] = {0};
        c.x[19] = AT(wf, 0), c.x[22] = AT(input, 0);
        frame(); uit_md_add(-25, 0); step_input(0, 0, 0);
        setv(&c, 13, 0); uit_md_load(&c, site(0x23dced8));
        float y = 1; uint32_t b; memcpy(&b, &y, 4); c.x[8] = 0xffffffff00000000ull | b;
        uit_md_load(&c, site(0x23dd070));
        memcpy(&y, &c.x[8], 4);
        CHECK(near(y, 3) && (c.x[8] >> 32) == 0);
    }
    // ---- Ultrahand: the held object moves with the mouse once a sample; a shake swings the stick
    {
        Cpu c = {0};
        c.x[19] = AT(aimobj, 0), c.sp = AT(hand_stack, 0);
        uit_md_hand_input(&c);   // Ultrahand is holding something
        frame(); uit_md_add(100, 0); step_input(0, 0, 0);
        setf(hand_stack, 0x60, 0.2f); setv(&c, 15, 0);
        uit_md_hand_input(&c);
        CHECK(near(getf(hand_stack, 0x60), 1.2f));
        uit_md_hand_input(&c);
        CHECK(near(getf(hand_stack, 0x60), 1.2f));   // the same sample: once
        realtime = 1, totk_frame_step[0] = 0.5f;      // 60 fps: half as much a step, as far a second
        frame(); uit_md_hand_input(&c); uit_md_add(100, 0); step_input(0, 0, 0);
        setf(hand_stack, 0x60, 0); uit_md_hand_input(&c);
        CHECK(near(getf(hand_stack, 0x60), 2));
        realtime = 0;
        int got = 0;
        for (int i = 0; i < 6; i++) {
            frame(); uit_md_hand_input(&c);
            uit_md_add(i & 1 ? -200 : 200, 0); step_input(0, 0, 0);
            got |= uit_md_shake() != 0;
        }
        CHECK(got);
        float pz = 0, yz = 0;
        frame(); uit_md_hand_input(&c); uit_md_add(200, 0); step_input(0, 1, 0);
        step_orbit(&pz, &yz);
        CHECK(getf(input, 0x420) == 0);   // the swing is not the camera's
        for (int i = 0; i < 20; i++) { frame(); step_input(0, 0, 0); }
        CHECK(uit_md_shake() == 0);
    }
    // ---- the picker has the mouse: the camera takes nothing
    {
        float pz = 0, yz = 0;
        frame(); step_input(0, 0, 0); step_orbit(&pz, &yz);
        frame(); step_input(0, 0, 0); step_orbit(&pz, &yz);
        uit_md_set_buttons(64, 1);
        frame(); uit_md_add(100, 0); step_input(0, 0, 0); yz = 0; step_orbit(&pz, &yz);
        CHECK(near(yz, 0));
        uit_md_take(now_ns, &dx, &dy);
        CHECK(near(dx, 100));
        uit_md_set_buttons(0, 0);
    }
    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "ok", checks, fails);
    return fails != 0;
}
