// [UIT 0524] Step timers (src/gfx/vkb_steps.h): the steps add up to the time from begin to the last mark, each mark
// charges only the time since the one before, time going backwards is ignored, and the line format is the one the
// logs use. Broken variant must fail: a mark that does not move `last` (time counted again by every later mark).
//   cc -O2 -Isrc/gfx tools/tests/test_steps.c -o /tmp/steps && /tmp/steps
#include <stdio.h>
#include "vkb_steps.h"

static void mark_broken(vkb_steps *s, int step, uint64_t now) { if (now > s->last) s->ns[step] += now - s->last; }
static int run(void (*mark)(vkb_steps *, int, uint64_t)) {
    vkb_steps s;
    vkb_steps_begin(&s, 1000);
    mark(&s, 0, 3000);   // step 0: 2000
    mark(&s, 2, 3500);   // step 2: 500
    mark(&s, 0, 4500);   // step 0: +1000
    mark(&s, 1, 4400);   // backwards: nothing
    mark(&s, 1, 10000);  // step 1: 5500
    return s.ns[0] == 3000 && s.ns[1] == 5500 && s.ns[2] == 500 && vkb_steps_sum(&s) == vkb_steps_total(&s) && vkb_steps_total(&s) == 9000;
}
int main(void) {
    int fails = 0;
    if (!run(vkb_steps_mark)) { puts("FAIL: steps"); fails++; }
    if (run(mark_broken)) { puts("FAIL: the variant that does not move last was not caught"); fails++; }
    vkb_steps s;
    vkb_steps_begin(&s, 0);
    vkb_steps_mark(&s, 0, 1500000);
    vkb_steps_mark(&s, 2, 4000000);
    static const char *const nm[3] = {"sort and merge", "snapshot", "copy commands"};
    char b[256];
    vkb_steps_fmt(&s, nm, 3, 0, b, sizeof b);
    if (strcmp(b, "sort and merge 1.50 ms; copy commands 2.50 ms")) { printf("FAIL: format: %s\n", b); fails++; }
    vkb_steps_fmt(&s, nm, 3, 1, b, sizeof b);
    if (strcmp(b, "sort and merge 1.50 ms; snapshot 0.00 ms; copy commands 2.50 ms")) { printf("FAIL: format with zeros: %s\n", b); fails++; }
    char tiny[20];
    vkb_steps_fmt(&s, nm, 3, 1, tiny, sizeof tiny);
    if (strlen(tiny) >= sizeof tiny) { puts("FAIL: overflow"); fails++; }
    vkb_steps_mark(&s, 99, 5000000);   // out of range: time passes, charged nowhere
    if (vkb_steps_total(&s) != 5000000 || vkb_steps_sum(&s) != 4000000) { puts("FAIL: out-of-range step"); fails++; }
    puts(fails ? "FAILURES" : "ok");
    return fails != 0;
}
