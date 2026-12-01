// [UIT 0469] Box test of the fence-wait tail bands (src/gfx/vkb_ftail.h): waits land in their frame, frames in their
// band, a frame's flags count once, a frame with no blocked wait still counts, and the line fits and names what it has.
// cc -O2 -Wall -Werror -Isrc/gfx tools/tests/test_ftail.c -o /tmp/t && /tmp/t
#include <stdatomic.h>
#include "vkb_ftail.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    CHECK(ft_band(16.7) == 0 && ft_band(17.5) == 1 && ft_band(18.9) == 1 && ft_band(20.5) == 2 && ft_band(33.3) == 2, "bands");
    ft_win w; memset(&w, 0, sizeof w);
    ft_frame a; memset(&a, 0, sizeof a);
    for (uint64_t f = 1; f <= 300; f++) {
        int tail = f % 10 == 0;
        if (tail) {   // a tail frame: two waits, one on a submission with game-memory GPU work
            ft_frame_add(&a, f, 2000000, FE_B_GM, 1, FW_GM | FW_POSTS);
            ft_frame_add(&a, f, 500000, FE_B_WB, 1, FW_WB | FW_POSTS);
        } else if (f % 3 == 0) ft_frame_add(&a, f, 300000, FE_NOW, 1, FW_POSTS);
        ft_frame_end(&w, f, tail ? 18.7 : 16.6, &a);
    }
    CHECK(w.frames[1] == 30 && w.frames[0] == 270 && w.frames[2] == 0, "frames by band (%llu %llu)", (unsigned long long)w.frames[0], (unsigned long long)w.frames[1]);
    CHECK(w.waits[1] == 60 && w.ns[1] == 30 * 2500000ull, "tail waits");
    CHECK(w.why_ns[1][FE_B_GM] == 30 * 2000000ull && w.why_ns[1][FE_B_WB] == 30 * 500000ull, "tail reasons");
    CHECK(w.flag_frames[1][6] == 30 && w.flag_ns[1][6] == 30 * 2500000ull && w.flag_frames[1][0] == 30, "a frame's flag counts once, its ms add up");
    CHECK(w.waits[0] == 90 && w.flag_frames[0][0] == 0, "normal frames");
    char b[1024];
    int n = ft_fmt(&w, 1, 300, b, (int)sizeof b);
    printf("%s\n", b);
    CHECK(n > 0 && strstr(b, "gpu-memory 2.00") && strstr(b, "GM 2.00/100%") && strstr(b, "buffer-copy-back 0.50"), "tail line");
    CHECK(ft_fmt(&w, 2, 300, b, (int)sizeof b) == 0 && !b[0], "an empty band has no line");
    char s[80]; n = ft_fmt(&w, 1, 300, s, (int)sizeof s);
    CHECK(n < (int)sizeof s && strlen(s) < sizeof s, "a short buffer is cut, not overrun");
    ft_frame_add(&a, 999, 1, 99, 0, 0);
    CHECK(a.why_ns[FE_N] == 1, "an odd reason goes to unasked");
    printf(fails ? "FAIL (%d)\n" : "ok\n", fails);
    return fails != 0;
}
