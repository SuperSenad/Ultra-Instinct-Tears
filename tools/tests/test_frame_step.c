/* [UIT 0067] Box test of src/host/fps_unlock.c's frame step: measured (the default) follows the real time between
 * presents; TOTK_FRAME_STEP=fixed keeps exactly 1/TOTK_FPS whatever the frames take.
 *   cc -O1 tools/tests/test_frame_step.c -o /tmp/t/fstep && /tmp/t/fstep && /tmp/t/fstep fixed */
#include "../../src/host/fps_unlock.c"
void runtime_profiler_frame(uint64_t now_ns) { (void)now_ns; }   // [UIT 0560] profiler.c is not part of this test

int main(int argc, char **argv) {
    int fixed = argc > 1 && !strcmp(argv[1], "fixed"), fails = 0;
    setenv("TOTK_FPS", "60", 1);
    if (fixed) setenv("TOTK_FRAME_STEP", "fixed", 1); else unsetenv("TOTK_FRAME_STEP");
    if (totk_fps_target() != 60 || fabsf(totk_frame_step[1] - 1 / 60.0f) > 1e-7f) { printf("FAIL start step\n"); fails++; }
    uint64_t t = 1000000000ull;
    for (int i = 0; i < 20; i++) runtime_frame_step_update(t += 22222222);   /* 45 FPS */
    float want = fixed ? 1 / 60.0f : 0.022222222f;
    if (fabsf(totk_frame_step[1] - want) > 1e-6f || fabsf(totk_frame_step[0] - want * 30) > 1e-5f || fabsf(totk_frame_step[2] - want * 60) > 1e-5f) {
        printf("FAIL step %g, wanted %g\n", totk_frame_step[1], want); fails++;
    }
    if (!fixed) {   /* [UIT 0354] presents 2 ms apart: the step stays at 1/240 s (TOTK_STEP_FLOOR=0 is not set here) */
        for (int i = 0; i < 20; i++) runtime_frame_step_update(t += 2000000);
        if (fabsf(totk_frame_step[1] - 1 / 240.0f) > 1e-6f) { printf("FAIL floor: step %g, wanted %g\n", totk_frame_step[1], 1 / 240.0f); fails++; }
    }
    /* [UIT 0550] every target offered keeps real speed at its own rate, live as well; others are refused */
    int rates[] = {60, 90, 120, 144, 165}, bad[] = {30, 0, 75, 240, -1};
    for (int k = 0; k < 5; k++) {
        if (!totk_fps_retarget(rates[k]) || totk_fps_target() != rates[k]) { printf("FAIL retarget %d\n", rates[k]); fails++; }
        double game = 0, real = 0;
        for (int i = 0; i < 600; i++) {
            uint64_t dt = (uint64_t)(1e9 / rates[k]) + (uint64_t)(i % 2 ? 900000 : 0) - (uint64_t)(i % 2 ? 0 : 900000);   /* +-0.9 ms from frame to frame */
            runtime_frame_step_update(t += dt);
            if (i >= 10) { game += totk_frame_step[1]; real += (double)dt * 1e-9; }
        }
        if (fabs(game / real - 1) > 0.005) { printf("FAIL %d FPS: the game runs at %.3f of real speed\n", rates[k], game / real); fails++; }
        if (totk_fps_retarget(bad[k])) { printf("FAIL %d FPS accepted\n", bad[k]); fails++; }
    }
    printf(fails ? "frame step (%s): failed\n" : "frame step (%s): all ok\n", fixed ? "fixed" : "measured");
    return fails;
}
