// [UIT 0494] The fog probe's log (src/gfx/vkb_fogprobe.c) without the game: passes grouped per frame, one frame every
// N seconds, values written again only when a buffer changes, late draws of a written frame left out, the buffers
// read and never written, the line formats of vkb_fogprobe.h, many threads at once.
// build: cc -O1 -Wall -Isrc tools/tests/test_fogprobe.c src/gfx/vkb_fogprobe.c -lpthread -o /tmp/t/fog && /tmp/t/fog
#include "gfx/vkb_fogprobe.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static int count(const char *t, const char *pre) {   // lines starting with pre
    int n = 0;
    for (const char *p = t; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        n += !strncmp(p, pre, strlen(pre));
    return n;
}
static char *text(FILE *f) {
    fflush(f);
    long n = ftell(f);
    char *b = calloc((size_t)n + 1, 1);
    rewind(f);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) b[0] = 0;
    return b;
}
static vkb_fog_draw draw(const char *fs, uint64_t rt, const float *cb, uint32_t size) {
    vkb_fog_draw d;
    memset(&d, 0, sizeof d);
    d.fs_key = fs, d.vs_key = "abcdef0123456789";
    d.rt_serial = rt, d.rt_fmt = 97, d.w = 1920, d.h = 1080, d.d_serial = 7, d.d_fmt = 126, d.dt = 1, d.dw = 0, d.df = 4;
    d.src_rgb = 2, d.dst_rgb = 5, d.eq_rgb = 1, d.src_a = 0, d.dst_a = 1, d.eq_a = 1;
    d.ncb = 1, d.cb[0].slot = 3, d.cb[0].size = size, d.cb[0].p = cb;
    return d;
}

typedef struct { int t; float *cb; } arg_t;
static void *worker(void *p) {
    arg_t *a = p;
    for (uint64_t f = 1; f <= 200; f++)
        for (int k = 0; k < 20; k++) {
            vkb_fog_draw d = draw(a->t & 1 ? "fog1" : "fog2", 10 + (uint64_t)(k & 3), a->cb, 64);
            vkb_fog_note(&d, 1000 + f, 5000.0 + (double)f / 60.0);
        }
    return NULL;
}

int main(void) {
    float cb[64];
    for (int i = 0; i < 64; i++) cb[i] = (float)i * 0.5f;
    float keep[64];
    memcpy(keep, cb, sizeof cb);
    FILE *f = tmpfile();
    vkb_fog_test_setup(f, 2.0, 2);
    // frame 1 (t=100): two passes, one of 3 draws; frame 2 (t=100.5): not due; frame 3 (t=102.1): due
    vkb_fog_draw a = draw("0123456789abcdefFOG", 11, cb, sizeof cb), b = draw("ffffeeeeddddcccc", 12, cb, 16);
    for (int i = 0; i < 3; i++) vkb_fog_note(&a, 1, 100.0);
    vkb_fog_note(&b, 1, 100.01);
    vkb_fog_note(&a, 2, 100.5);
    vkb_fog_note(&a, 1, 100.6);   // late draw of frame 1, after frame 2 began: left out
    vkb_fog_note(&a, 3, 102.1);
    cb[0] = 42.0f;   // frame 4 (t=104.2): the buffer changed: a V line again
    vkb_fog_note(&a, 4, 104.2);
    vkb_fog_flush();
    char *t = text(f);
    CHECK(count(t, "F ") == 3);   // frames 1, 3, 4
    CHECK(strstr(t, "F 1 ") && !strstr(t, "F 2 ") && strstr(t, "F 3 ") && strstr(t, "F 4 "));
    CHECK(strstr(t, " passes 2 draws 4\n"));   // frame 1
    CHECK(strstr(t, "P 0123456789ab abcdef012345 n=3 rt=11:97:1920x1080 d=7:126 z=104 b=2/5/1,0/1/1 cb=c3:256#"));
    CHECK(strstr(t, "P ffffeeeedddd abcdef012345 n=1 rt=12:97:1920x1080"));
    CHECK(count(t, "P ") == 4);
    // V: frame 1 two (one per shader), frame 3 none (same buffer), frame 4 one (changed); 2 vec4 = 8 values, b: 16 bytes = 4
    CHECK(count(t, "V ") == 3);
    CHECK(strstr(t, "V 0123456789ab c3#") && strstr(t, " | 0 0.5 1 1.5 | 2 2.5 3 3.5\n"));
    CHECK(strstr(t, " | 42 0.5 1 1.5 | 2 2.5 3 3.5\n"));
    CHECK(strstr(t, "V ffffeeeedddd c3#") && strstr(t, " | 0 0.5 1 1.5\n"));
    // times are local HH:MM:SS.mmm
    const char *F1 = strstr(t, "F 1 ");
    CHECK(F1 && F1[6] == ':' && F1[9] == ':' && F1[12] == '.');
    CHECK(!memcmp(keep + 1, cb + 1, sizeof cb - 4));   // read only
    free(t);
    fclose(f);
    // no buffer, no keys
    f = tmpfile();
    vkb_fog_test_setup(f, 0.0, 8);
    vkb_fog_draw n = draw(NULL, 1, NULL, 0);
    n.ncb = 0, n.d_serial = 0;
    vkb_fog_note(&n, 5, 10.0);
    vkb_fog_flush();
    t = text(f);
    CHECK(strstr(t, "P - abcdef012345 n=1 rt=1:97:1920x1080 d=- z=104 b=2/5/1,0/1/1 cb=-\n") && count(t, "V ") == 0);
    free(t);
    fclose(f);
    // more than 96 passes in a frame: the rest counted, not listed
    f = tmpfile();
    vkb_fog_test_setup(f, 0.0, 1);
    for (int i = 0; i < 120; i++) { vkb_fog_draw d = draw("x", 100 + (uint64_t)i, cb, 16); vkb_fog_note(&d, 9, 20.0); }
    vkb_fog_flush();
    t = text(f);
    CHECK(count(t, "P ") == 96 && strstr(t, "passes 96 draws 120 (more passes not listed)"));
    free(t);
    fclose(f);
    // four threads, 200 frames at 60 per second, every 1 s: about 4 frames, each pass counted whole
    f = tmpfile();
    vkb_fog_test_setup(f, 1.0, 1);
    pthread_t th[4];
    arg_t args[4];
    for (int i = 0; i < 4; i++) { args[i].t = i; args[i].cb = cb; pthread_create(&th[i], NULL, worker, &args[i]); }
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
    vkb_fog_flush();
    t = text(f);
    int frames = count(t, "F ");
    CHECK(frames >= 3 && frames <= 5 && count(t, "P ") <= frames * 8);
    free(t);
    fclose(f);
    printf("%s: %d checks, %d failed (fog probe: grouping, every N s, V on change, late draws, overflow, threads: %d frames)\n",
           fails ? "FAIL" : "ok", checks, fails, frames);
    return fails != 0;
}
