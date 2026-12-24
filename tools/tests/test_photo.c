// [UIT 0585] Photo mode's camera math.
// cc -std=gnu11 -O2 -Wall -Wextra -Isrc/host tools/tests/test_photo.c -o /tmp/test_photo -lm && /tmp/test_photo
#define _GNU_SOURCE
#include "uit_photo_math.h"
#include <stdio.h>
static int bad, n;
#define CHECK(x) do { n++; if (!(x)) bad++, printf("FAIL line %d: %s\n", __LINE__, #x); } while (0)
static int near_(double a, double b) { return fabs(a - b) < 1e-6; }
static double dot(UitV3 a, UitV3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
int main(void) {
    UitPhotoCam c, z;
    // every direction comes back as it went in
    for (int i = 0; i < 24; i++) for (int j = -5; j <= 5; j++) {
        double y = i * M_PI / 12 - M_PI, p = j * 0.25;
        UitV3 at = {-265, 125, -135}, d = {sin(y) * cos(p), sin(p), -cos(y) * cos(p)}, to = {at.x + d.x * 6, at.y + d.y * 6, at.z + d.z * 6};
        CHECK(uph_start(&c, at, to));
        UitV3 f = uph_forward(&c), u = uph_up(&c), r = uph_right(&c);
        CHECK(near_(f.x, d.x) && near_(f.y, d.y) && near_(f.z, d.z));
        CHECK(near_(dot(f, u), 0) && near_(dot(u, u), 1) && near_(dot(r, u), 0) && u.y >= 0);
        c.roll = 0.7;
        u = uph_up(&c);
        CHECK(near_(dot(f, u), 0) && near_(dot(u, u), 1));
    }
    UitV3 o = {0, 0, 0}, north = {0, 0, -5}, nan_ = {NAN, 0, 0}, up = {0, 5, 0};
    CHECK(!uph_start(&c, o, o) && !uph_start(&c, nan_, north) && !uph_start(&c, o, nan_));
    CHECK(uph_start(&c, o, up) && c.pitch == 1.5);
    CHECK(uph_start(&c, o, north) && near_(c.yaw, 0) && near_(c.pitch, 0));
    z = c;
    // ahead is where it looks, right is right, up is up
    UitPhotoIn in = {.ahead = 1, .speed = 5};
    uph_step(&c, &in, 0.1); CHECK(near_(c.pos.z, -0.5) && near_(c.pos.x, 0));
    c = z, in = (UitPhotoIn){.side = 1, .speed = 5}; uph_step(&c, &in, 0.1); CHECK(near_(c.pos.x, 0.5) && near_(c.pos.z, 0));
    c = z, in = (UitPhotoIn){.up = 1, .speed = 5, .fast = 1}; uph_step(&c, &in, 0.1); CHECK(near_(c.pos.y, 2.0));
    c = z, in = (UitPhotoIn){.turn = 1}; uph_step(&c, &in, 0.1); CHECK(c.yaw > 0 && uph_forward(&c).x > 0);
    c = z, in = (UitPhotoIn){.tilt = 1}; for (int i = 0; i < 100; i++) uph_step(&c, &in, 0.1); CHECK(near_(c.pitch, 1.5));
    c = z, in = (UitPhotoIn){.look_yaw = 0.2}; uph_step(&c, &in, 0); CHECK(near_(c.yaw, 0.2));
    c = z, in = (UitPhotoIn){.zoom = 1}; for (int i = 0; i < 100; i++) uph_step(&c, &in, 0.1); CHECK(near_(c.zoom, UIT_PHOTO_ZOOM_MIN));
    in.zoom = -1; for (int i = 0; i < 100; i++) uph_step(&c, &in, 0.1); CHECK(near_(c.zoom, UIT_PHOTO_ZOOM_MAX));
    // never further than the world that is loaded, and it can still slide along the edge
    c = z, in = (UitPhotoIn){.ahead = 1, .fast = 1, .speed = 5};
    for (int i = 0; i < 400; i++) uph_step(&c, &in, 0.1);
    CHECK(near_(sqrt(dot(c.pos, c.pos)), UIT_PHOTO_REACH));
    in = (UitPhotoIn){.side = 1, .speed = 5}; uph_step(&c, &in, 0.1); CHECK(c.pos.x > 0.4 && sqrt(dot(c.pos, c.pos)) <= UIT_PHOTO_REACH + 1e-6);
    // opposite buttons: as doubles, the way the controller's are used
    double t = uph_two(1u << 10, 10, 9); CHECK(t == 1);
    t = uph_two(1u << 9, 10, 9); CHECK(t == -1);
    t = uph_two(3u << 9, 10, 9); CHECK(t == 0);
    t = uph_two(0, 10, 9); CHECK(t == 0);
    // a long hitch is one short step
    c = z, in = (UitPhotoIn){.ahead = 1, .speed = 5}; uph_step(&c, &in, 30); CHECK(near_(c.pos.z, -0.5));
    printf("%d checks, %d failed\n", n, bad);
    return bad != 0;
}
