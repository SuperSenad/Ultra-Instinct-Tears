// [UIT 0457] Box test of host functions in the dispatch cache (src/runtime/dispatch.c): calls through rt_dispatch reach
// the right host function and native routine on the first call and on cached calls, with and without host-depth
// tracking, with lifted functions in between, a host function that calls
// another host function through the dispatcher, and TOTK_DISPATCH_HLE_CACHE=0 (nothing cached). Blocking (nn::fs) and
// missing host functions keep the old path.
//   clang -O2 -march=x86-64-v3 -Isrc/runtime tools/tests/test_dispatch_hle.c -o /tmp/dh && /tmp/dh
#include "../../src/runtime/dispatch.c"
#include <stdio.h>

// ---- what dispatch.c links against
static void lifted_a(Cpu *c) { c->x[0] = c->x[0] * 3 + 1; }
static void lifted_b(Cpu *c) { c->x[0] ^= 0x55; }
const uint64_t main_fn_addrs[] = {0x8000040000ull, 0x8000044000ull};
const GuestFn main_fn_ptrs[] = {lifted_a, lifted_b};
const uint64_t main_fn_count = 2;
const uint64_t subsdk0_fn_addrs[] = {0x8100000000ull};
const GuestFn subsdk0_fn_ptrs[] = {lifted_b};
const uint64_t subsdk0_fn_count = 1;
const uint64_t sdk_fn_addrs[] = {0x8200000000ull};
const GuestFn sdk_fn_ptrs[] = {lifted_b};
const uint64_t sdk_fn_count = 1;
__attribute__((section("hle_impls"))) const HleImplEntry hle_dummy = {0};
const char *loader_symbol_at(uint64_t a, uint64_t *o) { (void)a; *o = 0; return "?"; }
void plat_commit(uint64_t a, uint64_t n) { (void)a; (void)n; }
uint64_t plat_counter(void) { return 0; }
uint64_t plat_counter_freq(void) { return 1; }
void plat_fatal_notice(void) {}
void plat_fault_detail(void) {}
uint64_t plat_now_ns(void) { return 0; }
void plat_print_backtrace(void) {}
const char *plat_symbol(uint64_t a, uint64_t *o) { (void)a; (void)o; return 0; }
const char *plat_symbol_pdb(uint64_t a, uint64_t *o, const char **l) { (void)a; (void)o; (void)l; return 0; }
int plat_timer_exact(void) { return 0; }
static int away_calls;
int runtime_core_away(void) { away_calls++; return 1; }
void runtime_core_back(int *a) { (void)a; }
void runtime_core_checkpoint(void) {}

// ---- host functions
static int depth_seen[8];
static int *g_depth;
#define FN(k) static void host_##k(Cpu *c) { depth_seen[k] = g_depth ? *g_depth : -1; c->x[0] = c->x[0] * 100 + k; }
FN(0) FN(1) FN(2) FN(3)
static uint64_t native_add(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return a + b;
}
static uint64_t native_mul(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return a * b + 0x100000000ull;
}
static uint64_t g_inner;
static void host_outer(Cpu *c) {   // a host function calling another host function through the dispatcher
    uint64_t pc = c->pc, x1 = c->x[1];
    c->pc = g_inner; c->x[0] = 7; c->x[1] = 8; rt_dispatch(c);   // native_add -> 15
    c->x[0] = c->x[0] * 1000 + (pc & 0xff) + x1; c->pc = pc;
}

static long bad;
#define CHECK(cond, ...) do { if (!(cond)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static uint64_t call(Cpu *c, uint64_t pc, uint64_t x0, uint64_t x1) { c->pc = pc; c->x[0] = x0; c->x[1] = x1; rt_dispatch(c); return c->x[0]; }

static void round_(Cpu *c, uint64_t *slot, uint64_t add, uint64_t mul, uint64_t fs, uint64_t outer, int tracked, int pass) {
    for (int k = 0; k < 4; k++) {
        uint64_t r = call(c, slot[k], 5 + k, 0);
        CHECK(r == (5 + k) * 100 + k, "pass %d tracked %d slot %d: %llu", pass, tracked, k, (unsigned long long)r);
        if (tracked) CHECK(depth_seen[k] == 1, "pass %d slot %d: host depth %d inside the host function", pass, k, depth_seen[k]);
    }
    CHECK(call(c, add, 40, 2) == 42, "pass %d native add", pass);
    CHECK(call(c, mul, 6, 7) == 42 + 0x100000000ull, "pass %d native mul (64-bit return)", pass);
    CHECK(call(c, 0x8000040000ull, 4, 0) == 13, "pass %d lifted a", pass);
    CHECK(call(c, 0x8000044000ull, 0, 0) == 0x55, "pass %d lifted b", pass);
    int aw = away_calls;
    CHECK(call(c, fs, 1, 2) == 3, "pass %d blocking native", pass);
    CHECK(away_calls == aw + 1, "pass %d blocking native gave the core up %d times", pass, away_calls - aw);
    CHECK(call(c, outer, 0, 3) == 15 * 1000 + (outer & 0xff) + 3, "pass %d nested host call", pass);
    if (g_depth) CHECK(*g_depth == 0, "pass %d host depth %d after the calls", pass, *g_depth);
}

int main(void) {
    static HostFn fns[4] = {host_0, host_1, host_2, host_3};
    uint64_t slot[4];
    for (int k = 0; k < 4; k++) { char n[16]; snprintf(n, sizeof n, "h%d", k); slot[k] = hle_register(n, fns[k]); }
    // natives, as hle_register_entry sets them up
    HleImplEntry ea = {0}, em = {0}, ef = {0};
    ea.name = "native_add"; ea.native = (void *)native_add; ea.ret = 'x';
    em.name = "native_mul"; em.native = (void *)native_mul; em.ret = 'x';
    ef.name = "_ZN2nn2fs8ReadFileEv"; ef.native = (void *)native_add; ef.ret = 'x';
    uint64_t add = hle_register_entry(ea.name, &ea), mul = hle_register_entry(em.name, &em), fs = hle_register_entry(ef.name, &ef);
    g_inner = add;
    uint64_t outer = hle_register("outer", host_outer);
    uint64_t missing = hle_register("missing", NULL);
    (void)missing;
    for (int mode = 0; mode < 4; mode++) {   // cache on/off x tracking off/on
        setenv("TOTK_DISPATCH_HLE_CACHE", mode & 1 ? "0" : "1", 1);
        dispatch_init();
        memset(dcache, 0, sizeof dcache);
        static int tobj[4] = {0, 0, 0, 0};   // thr_t: int preempt, int host depth
        Cpu c; memset(&c, 0, sizeof c);
        rt_host_track = mode >> 1;
        c.thread = rt_host_track ? (void *)tobj : NULL;
        g_depth = rt_host_track ? &tobj[1] : NULL;
        for (int pass = 0; pass < 3; pass++) round_(&c, slot, add, mul, fs, outer, rt_host_track, pass);
        int cached = 0;
        for (int i = 0; i < DCACHE; i++) if (dcache[i].addr >= HLE_BASE && dcache[i].addr < HLE_BASE + HLE_SIZE) cached++;
        if (mode & 1) CHECK(cached == 0, "mode %d: %d host slots cached with TOTK_DISPATCH_HLE_CACHE=0", mode, cached);
        else CHECK(cached == 7, "mode %d: %d host slots cached (4 functions, 2 natives, outer; not the blocking one)", mode, cached);
        for (int i = 0; i < DCACHE; i++) if (dcache[i].addr == fs) CHECK(0, "mode %d: the blocking slot is cached", mode);
        printf("mode %d (cache %s, tracking %s): %d host slots cached\n", mode, mode & 1 ? "off" : "on", mode >> 1 ? "on" : "off", cached);
    }
    printf(bad ? "dispatch_hle: %ld FAILED\n" : "dispatch_hle: OK\n", bad);
    return bad != 0;
}
