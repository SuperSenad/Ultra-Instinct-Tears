/* [UIT 0480] HD texture packs: the texture heap growth (src/host/romfix.c romfix_heapdef with tex_kib,
 * romfix_heapdef_tex_kib / _file_tex_kib) and the amount (src/host/uit_display.c uit_tex_heap_extra_kib: the larger of
 * TOTK_TEX_HEAP_EXTRA_MB and a mod's table, at most 4 GiB), on made-up HeapDef tables (no game data).
 *   cc -O1 -I<zstd.h folder> tools/tests/test_heap_tex.c src/host/romfix.c src/host/prompts.c src/host/prompt_live.c src/host/uit_display.c -lzstd -lm -o /tmp/t/heaptex */
#include "../../src/host/romfix.h"
#include "../../src/host/uit_display.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

const int main_output_res_patch = 1, main_aspect_patch = 1, main_shadow_patch = 1;   /* the lift switches uit_display.c reads */
static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

#include "heapdef_fixture.h"

static const char *const NAMES[] = {"DynamicTextureAllocatorMem", "Graphics", "TextureHeap", ROMFIX_TEX_PARENT, "RSDB"};
static uint64_t hook_kib;
static uint64_t hook(void) { return hook_kib; }

int main(void) {
    const int32_t game[] = {113664, 201728, ROMFIX_TEX_HEAP_KIB, 1200000, 40000};
    HdBuf g = heapdef_n(5, NAMES, game);
    CHECK(romfix_heapdef_tex_kib(g.d, g.n) == ROMFIX_TEX_HEAP_KIB);
    CHECK(romfix_heapdef(g.d, g.n, 0, 3419000, 1) == 1);
    CHECK(heapdef_n_size(&g, 0) == 113664 && heapdef_n_size(&g, 1) == 201728);                       /* the canvas heaps: as they were */
    CHECK(heapdef_n_size(&g, 2) == ROMFIX_TEX_HEAP_KIB + 3419000 && heapdef_n_size(&g, 3) == 1200000 + 3419000 && heapdef_n_size(&g, 4) == 40000);
    CHECK(romfix_heapdef_tex_kib(g.d, g.n) == ROMFIX_TEX_HEAP_KIB + 3419000);
    free(g.d);
    g = heapdef_n(5, NAMES, game);
    CHECK(romfix_heapdef(g.d, g.n, 2048, 1024, 1) == 1 && heapdef_n_size(&g, 0) == 113664 + 2048 && heapdef_n_size(&g, 2) == ROMFIX_TEX_HEAP_KIB + 1024);
    free(g.d);
    /* no TextureHeap: the canvas growth still goes in, the texture growth is left out */
    g = heapdef_n(2, NAMES, game);
    CHECK(romfix_heapdef_tex_kib(g.d, g.n) == 0);
    CHECK(romfix_heapdef(g.d, g.n, 2048, 1024, 1) == 1 && heapdef_n_size(&g, 0) == 113664 + 2048);
    free(g.d);
    /* damaged tables: never past the data (run under -fsanitize=address) */
    srand(11);
    HdBuf good = heapdef_n(5, NAMES, game);
    for (int it = 0; it < 4000; it++) {
        size_t n = it % 4 ? good.n : (size_t)rand() % good.n;
        uint8_t *d = malloc(n ? n : 1);
        memcpy(d, good.d, n);
        for (int f = 0; f < 1 + it % 6; f++) if (n) d[(size_t)rand() % n] = (uint8_t)rand();
        romfix_heapdef(d, n, 512, 4096, it % 2);
        (void)romfix_heapdef_tex_kib(d, n);
        free(d);
    }
    /* a pack's file as stored (zstd without a dictionary) */
    const int32_t pack[] = {113664, 201728, ROMFIX_TEX_HEAP_KIB + 3419000, 1200000 + 3419000, 40000};
    HdBuf p = heapdef_n(5, NAMES, pack);
    size_t cap = ZSTD_compressBound(p.n), zn;
    uint8_t *z = malloc(cap);
    zn = ZSTD_compress(z, cap, p.d, p.n, 3);
    CHECK(!ZSTD_isError(zn) && romfix_heapdef_file_tex_kib(z, zn, NULL) == ROMFIX_TEX_HEAP_KIB + 3419000);
    CHECK(romfix_heapdef_file_tex_kib(z, zn / 2, NULL) == 0 && romfix_heapdef_file_tex_kib(NULL, 0, NULL) == 0);
    free(z), free(p.d), free(good.d);

    /* the amount */
    const char *bad[] = {"-", "", "x", "5000", "12a"};
    for (int i = 0; i < 5; i++) { setenv("TOTK_TEX_HEAP_EXTRA_MB", bad[i], 1); CHECK(uit_tex_heap_setting_kib() == 0); }
    setenv("TOTK_TEX_HEAP_EXTRA_MB", "1024", 1);
    CHECK(uit_tex_heap_setting_kib() == 1024 * 1024);
    hook_kib = 3419000;   /* the pack asks for more than the setting: the pack's */
    uit_mod_tex_heap_hook = hook;
    CHECK(uit_tex_heap_extra_kib() == 3419000);
    CHECK(uit_tex_heap_extra_bytes() == ((3419000ull << 10) + 0x1fffff) / 0x200000 * 0x200000);
    hook_kib = 1;         /* decided once */
    CHECK(uit_tex_heap_extra_kib() == 3419000);
    CHECK(romfix_wants(ROMFIX_HEAPDEF));
    printf("heap tex: %s\n", fails ? "FAILED" : "all ok");
    return fails != 0;
}
