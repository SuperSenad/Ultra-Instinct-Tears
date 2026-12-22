// [UIT 0561] cc -O2 -Wall -Werror tools/tests/test_gpu_others.c -o /tmp/go && /tmp/go
#include "../../src/host/uit_gpu_others.h"
#define CHECK(c) do { if (!(c)) { printf("FAIL %d %s\n", __LINE__, #c); return 1; } } while (0)
int main(void) {
    unsigned p; char e[24];
    CHECK(go_parse("pid_1234_luid_0x00000000_0x0001_phys_0_eng_3_engtype_VideoEncode", &p, e, sizeof e) && p == 1234 && !strcmp(e, "VideoEncode"));
    CHECK(go_parse("pid_7_luid_x_eng_9_engtype_", &p, e, sizeof e) && !strcmp(e, "other"));
    CHECK(!go_parse("_total", &p, e, sizeof e));
    go_use a[4], b[4]; int na = 0, nb = 0;
    go_add(a, &na, 4, 1, "3D", 100); go_add(a, &na, 4, 1, "3D", 50); go_add(a, &na, 4, 2, "Copy", 500);
    go_add(b, &nb, 4, 1, "3D", 450); go_add(b, &nb, 4, 2, "Copy", 20); go_add(b, &nb, 4, 3, "3D", 900); go_add(b, &nb, 4, 4, "3D", 0);
    CHECK(na == 2 && a[0].t == 150);
    nb = go_diff(a, na, b, nb);
    CHECK(nb == 3 && b[0].pid == 3 && b[0].t == 900 && b[1].pid == 1 && b[1].t == 300 && b[2].pid == 2 && b[2].t == 20);
    CHECK(go_desktop_heavy("dwm.exe", "3D", 23.1) && !go_desktop_heavy("dwm.exe", "3D", 6.95) && !go_desktop_heavy("dwm.exe", "VideoEncode", 50) && !go_desktop_heavy("obs64.exe", "3D", 50));   // [UIT 0567]
    printf("ok\n");
    return 0;
}
