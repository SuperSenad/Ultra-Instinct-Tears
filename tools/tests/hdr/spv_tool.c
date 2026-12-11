/* [UIT 0492] tools/tests/test_hdr_spv.py's driver for src/gfx/vkb_hdr_spv.c:
 *   spv_tool swap <game.spv> <replacement.spv> <out.spv>   prints the result (1 swapped, 0 not)
 *   spv_tool unclamp <in.spv> <out.spv>                    prints the clamps changed (or -1 / 0) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vkb_hdr_spv.h"

static uint32_t *rd(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) { perror(p); exit(2); }
    fseek(f, 0, SEEK_END); long s = ftell(f); fseek(f, 0, SEEK_SET);
    uint32_t *w = malloc((size_t)s);
    if (fread(w, 1, (size_t)s, f) != (size_t)s) exit(2);
    fclose(f);
    *n = (size_t)s / 4;
    return w;
}
static void wr(const char *p, const uint32_t *w, size_t n) {
    FILE *f = fopen(p, "wb");
    fwrite(w, 4, n, f);
    fclose(f);
}
int main(int argc, char **argv) {
    size_t n, m;
    if (argc == 5 && !strcmp(argv[1], "swap")) {
        uint32_t *g = rd(argv[2], &n), *r = rd(argv[3], &m);
        int k = vkb_hdr_tonemap_swap(&g, &n, r, m);
        wr(argv[4], g, n);
        printf("%d\n", k);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "unclamp")) {
        uint32_t *g = rd(argv[2], &n);
        int k = vkb_hdr_fsr_unclamp(g, &n);
        wr(argv[3], g, n);
        printf("%d\n", k);
        return 0;
    }
    return 2;
}
