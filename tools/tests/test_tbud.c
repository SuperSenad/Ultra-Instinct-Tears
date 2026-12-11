// [UIT 0526] src/gfx/uit_tbud.h: occupied time per thread, what limited a frame, the lines (no Windows, no threads).
#define UIT_TBUD_PURE
#include "uit_tbud.h"
#include <math.h>
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } } while (0)
static uit_tb_in base(double w) {
    uit_tb_in in; memset(&in, 0, sizeof in);
    in.w = w;
    for (int i = 0; i < TB_N; i++) in.cpu[i] = -1;
    return in;
}
int main(void) {
    double occ[TB_N];
    // the main thread busy all frame, the others waiting: limited by the main thread
    uit_tb_in a = base(20);
    a.ft[TBW_GAME] = 15; a.mn[TBM_BLOCK] = 0.5; a.x[TBX_IDLE] = 12; a.nrec = 2; a.rec_idle[1] = 14; a.rec_idle[2] = 16;
    CHECK(uit_tb_frame_occ(&a, occ) == TBL_MAIN, "main thread limits");
    CHECK(fabs(occ[TB_MAIN] - 19.5) < 1e-9 && fabs(occ[TB_FRAME] - 5) < 1e-9 && fabs(occ[TB_X] - 8) < 1e-9, "occupied = interval less waits");
    CHECK(fabs(occ[TB_REC0 + 1] - 6) < 1e-9 && fabs(occ[TB_REC0 + 2] - 4) < 1e-9 && occ[TB_REC0] < 0, "recording threads 1..nrec");
    // nobody at 90 %: none
    uit_tb_in b = base(20);
    b.ft[TBW_GPU] = 10; b.mn[TBM_CORE] = 5; b.x[TBX_REC] = 3; b.nrec = 0;
    CHECK(uit_tb_frame_occ(&b, occ) == TBL_NONE, "none below 90 %");
    // a recording thread at 100 %
    uit_tb_in c = base(16);
    c.ft[TBW_X] = 10; c.mn[0] = -1; c.x[TBX_REC] = 9; c.nrec = 3; c.rec_idle[1] = 0; c.rec_idle[2] = 10; c.rec_idle[3] = 12;
    CHECK(uit_tb_frame_occ(&c, occ) == TBL_REC && occ[TB_MAIN] < 0, "a recording thread limits; main unknown");
    // waits over the interval are clamped; unknown frame thread
    uit_tb_in d = base(10);
    d.ft[0] = -1; d.x[TBX_IDLE] = 30; d.mn[TBM_SLEEP] = -5;
    CHECK(uit_tb_frame_occ(&d, occ) == TBL_MAIN && occ[TB_X] == 0 && occ[TB_FRAME] < 0 && occ[TB_MAIN] == 10, "clamped, negatives ignored");
    CHECK(uit_tb_frame_occ(&(uit_tb_in){0}, occ) == -1, "no interval");
    // accumulate and format
    uit_tb_acc acc; memset(&acc, 0, sizeof acc);
    a.cpu[TB_MAIN] = 18; a.cpu[TB_REC0 + 1] = 5; a.cpu[TB_REC0 + 2] = 3;
    uit_tb_add(&acc, &a); uit_tb_add(&acc, &b); uit_tb_add(&acc, &c);
    CHECK(acc.frames == 3 && acc.lim[TBL_MAIN] == 1 && acc.lim[TBL_NONE] == 1 && acc.lim[TBL_REC] == 1, "counts");
    CHECK(acc.n_mn == 2 && fabs(acc.occ[TB_MAIN] - (19.5 + 15)) < 1e-9, "main averaged over its frames");
    CHECK(fabs(acc.rec_occ_max - (6 + 16)) < 1e-9 && fabs(acc.rec_cpu_max - 5) < 1e-9, "busiest recording thread of each frame");
    char l1[2048], l2[512];
    uit_tb_format(&acc, l1, sizeof l1, l2, sizeof l2);
    CHECK(strstr(l1, "frame 18.67 ms") && strstr(l1, "main thread occupied 17.25 (on a CPU 18.00)"), l1);
    CHECK(strstr(l1, "recording threads (3): the busiest of each frame occupied 7.33"), l1);
    CHECK(strstr(l2, "3 frames: the frame thread 0, the main thread 1, the translation thread 0, a recording thread 1, none") != NULL, l2);
    for (const char *p = l1; *p; p++) CHECK((unsigned char)*p < 128, "ASCII");
    char tiny[40]; uit_tb_format(&acc, tiny, sizeof tiny, l2, 20);
    CHECK(strlen(tiny) < 40 && strlen(l2) < 20, "never past the buffer");
    // layers: ranked by their sum, zeros left out
    double ms[LAY_N][LAYC_N] = {{0}};
    ms[LAY_WB][LAYC_X] = 1.5; ms[LAY_CALLCMD][LAYC_GAME] = 2.0; ms[LAY_VPOOL][LAYC_REC] = 0.25; ms[LAY_VPOOL][LAYC_X] = 0.25;
    char lb[1024]; uit_lay_format(ms, lb, sizeof lb);
    const char *p1 = strstr(lb, "NVN command"), *p2 = strstr(lb, "copy back"), *p3 = strstr(lb, "virtual pools 0.500");
    CHECK(p1 && p2 && p3 && p1 < p2 && p2 < p3 && !strstr(lb, "presync"), lb);
    double z[LAY_N][LAYC_N] = {{0}}; uit_lay_format(z, lb, sizeof lb);
    CHECK(!strcmp(lb, "none measured"), "none");
    char ls[30]; uit_lay_format(ms, ls, sizeof ls);
    CHECK(strlen(ls) < 30, "layers never past the buffer");
    // the threshold: occupied 90 % limits, 89.5 % does not
    uit_tb_in e = base(20); e.ft[TBW_GPU] = 20; e.mn[TBM_BLOCK] = 2; e.x[TBX_IDLE] = 20;
    CHECK(uit_tb_frame_occ(&e, occ) == TBL_MAIN, "90 % limits");
    e.mn[TBM_BLOCK] = 2.1;
    CHECK(uit_tb_frame_occ(&e, occ) == TBL_NONE, "89.5 % does not");
    puts(fails ? "FAILURES" : "ok");
    return fails != 0;
}
