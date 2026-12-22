// [UIT 0555] Test of TOTK_CMD_BUF_POOL (src/gfx/nvn/nvn_cmd_pool.h, used by cmd_reserve and copy_drop in src/gfx/nvn/hle_nvn.c):
// sizes, reuse, contents kept over a growth, the limit on what is kept, four threads recording and freeing at once with
// no block given to two of them, and off = plain malloc.
// cc -O2 -pthread -Wall -Werror tools/tests/test_cmd_pool.c -o /tmp/t && /tmp/t
#include "../../src/gfx/nvn/nvn_cmd_pool.h"
#include <malloc.h>
#include <stdio.h>
static _Atomic int fails;
#define CHECK(c, ...) do { if (!(c) && fails++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
typedef struct { uint8_t *p; size_t cap, used; } rec;
static void *worker(void *arg) {
    uint64_t s = 88172645463325252ull * (uint64_t)(uintptr_t)arg, tag = (uint64_t)(uintptr_t)arg << 56;
    rec live[6] = {0};
    for (int i = 0; i < 4000; i++) {
        rec *r = &live[i % 6];
        if (r->p) {   // still what this thread wrote
            for (size_t k = 0; k + 8 <= r->used; k += 4096) { uint64_t v; memcpy(&v, r->p + k, 8); if (v != (tag | k)) { CHECK(0, "a block changed under its owner"); break; } }
            cmd_pool_put(r->p, r->cap);
        }
        *r = (rec){0};
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        size_t want = 70000 + s % 900000, cap = 65536;
        r->p = cmd_pool_grow(NULL, 0, 0, &cap); r->cap = cap;
        while (r->used < want) {
            if (r->used + 4096 > r->cap) { cap = r->cap * 2; r->p = cmd_pool_grow(r->p, r->cap, r->used, &cap); r->cap = cap; }
            uint64_t v = tag | r->used; memcpy(r->p + r->used, &v, 8); r->used += 4096;
        }
    }
    for (int i = 0; i < 6; i++) cmd_pool_put(live[i].p, live[i].cap);
    return NULL;
}
int main(void) {
    size_t c = 65536; uint8_t *a = cmd_pool_get(&c); CHECK(a && c == 65536, "64 KiB");
    c = 65537; uint8_t *b = cmd_pool_get(&c); CHECK(b && c == 131072, "rounded up to %zu", c);
    c = 1; uint8_t *d = cmd_pool_get(&c); CHECK(d && c == 65536, "never below 64 KiB");
    cmd_pool_put(a, 65536); c = 65536; CHECK(cmd_pool_get(&c) == a, "given back, then used again");
    cmd_pool_put(a, 65536); cmd_pool_put(b, 131072); cmd_pool_put(d, 65536);
    CHECK(g_cmd_pool_bytes == 262144, "kept %zu", g_cmd_pool_bytes);
    cmd_pool_put(malloc(70000), 70000); CHECK(g_cmd_pool_bytes == 262144, "a block of another size is freed");
    c = (size_t)65 << 20; uint8_t *big = cmd_pool_get(&c); CHECK(big && c == (size_t)65 << 20, "above 64 MiB: the heap"); cmd_pool_put(big, c);
    uint8_t *m[8]; for (int i = 0; i < 8; i++) { c = (size_t)32 << 20; m[i] = cmd_pool_get(&c); }
    for (int i = 0; i < 8; i++) cmd_pool_put(m[i], (size_t)32 << 20);
    CHECK(g_cmd_pool_bytes <= CMD_POOL_MAX, "limit: %zu", g_cmd_pool_bytes);
    pthread_t t[4]; for (uintptr_t i = 0; i < 4; i++) pthread_create(&t[i], NULL, worker, (void *)(i + 1));
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    size_t sum = 0; for (int k = 0; k <= CMD_POOL_HI; k++) for (cmd_pool_blk *q = g_cmd_pool[k]; q; q = q->next) sum += (size_t)1 << k;
    CHECK(sum == g_cmd_pool_bytes && sum <= CMD_POOL_MAX, "lists hold %zu, counted %zu", sum, g_cmd_pool_bytes);
    printf("used again %llu, new %llu\n", (unsigned long long)g_cmd_pool_hit, (unsigned long long)g_cmd_pool_miss);
    CHECK(g_cmd_pool_hit > 20 * g_cmd_pool_miss, "hardly used again");
    g_cmd_pool_on = 0; uint64_t h = g_cmd_pool_hit; size_t kb = g_cmd_pool_bytes;
    c = 65536; uint8_t *o = cmd_pool_grow(NULL, 0, 0, &c); memset(o, 7, c); c = 200000; o = cmd_pool_grow(o, 65536, 65536, &c);
    CHECK(c == 200000 && o[65535] == 7 && g_cmd_pool_hit == h, "off: realloc as before"); cmd_pool_put(o, 200000); CHECK(g_cmd_pool_bytes == kb, "off: nothing kept");
    FILE *f = fopen("src/gfx/nvn/hle_nvn.c", "r");
    if (f) { static char s[4 << 20]; size_t n = fread(s, 1, sizeof s - 1, f); s[n] = 0; fclose(f);
        CHECK(strstr(s, "cmd_pool_grow(o->seg,") && strstr(s, "cmd_pool_put(pf, sz)") && strstr(s, "cmd_seg_free(CB(c)->seg"), "hle_nvn.c does not use the pool"); }
    printf(fails ? "%d failed\n" : "all ok\n", (int)fails); return fails != 0;
}
