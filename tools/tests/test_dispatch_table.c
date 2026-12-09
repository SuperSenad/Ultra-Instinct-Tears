// [UIT 0526] Box test of the one function table for indirect calls (src/runtime/dispatch_table.h, src/runtime/dispatch.c
// TOTK_DISPATCH_TABLE):
// 1. the table alone: random lookups (function starts, addresses inside, misaligned, outside) and fills from 8 threads
//    at once give either nothing or exactly the function a search gives, never part of a value;
// 2. through rt_dispatch: lifted functions in three neighbouring modules are reached correctly on the first call and
//    after it, each address takes the slow path once (rt_dispatch_stats), host (HLE) functions keep the per-thread
//    cache, 8 threads calling at once agree, and TOTK_DISPATCH_TABLE=0 gives the same results through the cache;
// 3. (information, not a pass condition) the time of a call through rt_dispatch with and without the table when the
//    calls go to more functions than the per-thread cache holds.
//   clang -O2 -march=x86-64-v3 -pthread -Isrc/runtime tools/tests/test_dispatch_table.c -o /tmp/dt && /tmp/dt
#include "../../src/runtime/dispatch.c"
#include <pthread.h>
#include <stdio.h>
#include <time.h>

static long bad;
#define CHECK(cond, ...) do { if (!(cond)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- lifted stand-ins: 16 different functions, address i goes to fn[i % 16]
#define K(k) static void lf_##k(Cpu *c) { c->x[0] = c->x[0] * 31 + k + 1; c->x[1]++; }
K(0) K(1) K(2) K(3) K(4) K(5) K(6) K(7) K(8) K(9) K(10) K(11) K(12) K(13) K(14) K(15)
static GuestFn const LF[16] = {lf_0, lf_1, lf_2, lf_3, lf_4, lf_5, lf_6, lf_7, lf_8, lf_9, lf_10, lf_11, lf_12, lf_13, lf_14, lf_15};
#define NMAIN 60000
#define NSUB 2000
#define NSDK 8000
// (filled at start: writable arrays under the names dispatch.c reads as const)
static uint64_t ma[NMAIN] __asm__("main_fn_addrs"); static GuestFn mp[NMAIN] __asm__("main_fn_ptrs"); const uint64_t main_fn_count = NMAIN;
static uint64_t ua[NSUB] __asm__("subsdk0_fn_addrs"); static GuestFn up[NSUB] __asm__("subsdk0_fn_ptrs"); const uint64_t subsdk0_fn_count = NSUB;
static uint64_t sa[NSDK] __asm__("sdk_fn_addrs"); static GuestFn sp_[NSDK] __asm__("sdk_fn_ptrs"); const uint64_t sdk_fn_count = NSDK;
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
int runtime_core_away(void) { return 1; }
void runtime_core_back(int *a) { (void)a; }
void runtime_core_checkpoint(void) {}
static void host_7(Cpu *c) { c->x[0] = c->x[0] * 100 + 7; }

static uint64_t rnd(uint64_t *s) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return *s; }
static uint64_t all[NMAIN + NSUB + NSDK]; static int allk[NMAIN + NSUB + NSDK]; static int nall;
static void setup(void) {
    uint64_t s = 88172645463325252ull, a = 0x800004000ull;
    struct { uint64_t *ad; GuestFn *f; int n; uint64_t gap; } m[3] = {{ma, mp, NMAIN, 0},
        {ua, up, NSUB, 0x40000}, {sa, sp_, NSDK, 0x80000}};
    for (int t = 0; t < 3; t++) {
        a += m[t].gap;
        for (int i = 0; i < m[t].n; i++) {
            a += 4 * (1 + rnd(&s) % 60);
            m[t].ad[i] = a; m[t].f[i] = LF[nall % 16]; all[nall] = a; allk[nall] = nall % 16; nall++;
        }
    }
}

// ---- 1. the table alone
static FnPtrTable T1;
static uint64_t *t1a; static int t1n;
static GuestFn ref1(uint64_t a) {
    int lo = 0, hi = t1n;
    while (lo < hi) { int mid = (lo + hi) / 2; if (t1a[mid] < a) lo = mid + 1; else hi = mid; }
    return lo < t1n && t1a[lo] == a ? LF[lo % 16] : NULL;
}
static void *w1(void *p) {
    uint64_t s = 0x9E3779B97F4A7C15ull ^ (uintptr_t)p;
    long b = 0;
    for (int it = 0; it < 2000000; it++) {
        uint64_t r = rnd(&s), i = r % t1n, a;
        switch ((r >> 32) % 6) {
        case 0: case 1: case 2: a = t1a[i]; break;
        case 3: a = t1a[i] + 4 * (1 + (r >> 40) % 8); break;
        case 4: a = t1a[i] + 1 + (r >> 40) % 3; break;
        default: a = (r >> 40) & 1 ? t1a[0] - 4 * (1 + (r >> 41) % 100) : t1a[t1n - 1] + 4 * (1 + (r >> 41) % 100);
        }
        GuestFn g = (GuestFn)ftab_get(&T1, a), want = ref1(a);
        if (g && g != want) b++;
        if (!g && want) ftab_put(&T1, a, (FtFn)want);
    }
    __atomic_fetch_add(&bad, b, __ATOMIC_RELAXED);
    if (b) printf("FAIL table alone: %ld wrong lookups in a thread\n", b);
    return 0;
}

// ---- 2. through rt_dispatch
static uint64_t expect(uint64_t x0, int k) { return x0 * 31 + k + 1; }
static void *w2(void *p) {
    uint64_t s = 0x1234567ull ^ (uintptr_t)p;
    Cpu c; memset(&c, 0, sizeof c);
    long b = 0;
    for (int it = 0; it < 300000; it++) {
        int i = (int)(rnd(&s) % nall);
        c.pc = all[i]; c.x[0] = it; rt_dispatch(&c);
        if (c.x[0] != expect(it, allk[i])) b++;
    }
    __atomic_fetch_add(&bad, b, __ATOMIC_RELAXED);
    if (b) printf("FAIL threads through rt_dispatch: %ld wrong results\n", b);
    return 0;
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
static double bench(int ntargets, uint64_t seed) {
    static uint64_t seq[1 << 20];
    uint64_t s = seed;
    for (int i = 0; i < (1 << 20); i++) seq[i] = all[rnd(&s) % ntargets * (nall / ntargets)];
    Cpu c; memset(&c, 0, sizeof c);
    double best = 1e18;
    for (int r = 0; r < 5; r++) {
        double t0 = now();
        for (int i = 0; i < (1 << 20); i++) { c.pc = seq[i]; rt_dispatch(&c); }
        double t = (now() - t0) / (1 << 20);
        if (t < best) best = t;
    }
    return best;
}

int main(void) {
    setup();
    // 1.
    t1a = all; t1n = nall;
    CHECK(ftab_init(&T1, all[0], all[nall - 1], (uintptr_t)lf_0 < (uintptr_t)lf_15 ? (uintptr_t)lf_0 - 4096 : (uintptr_t)lf_15 - 4096,
                    ((uintptr_t)lf_0 > (uintptr_t)lf_15 ? (uintptr_t)lf_0 : (uintptr_t)lf_15) + 4096), "the table is made");
    CHECK(!ftab_get(&T1, all[0] + 2) && !ftab_get(&T1, all[0] - 4) && !ftab_get(&T1, all[nall - 1] + 4), "misaligned / outside: nothing");
    { FnPtrTable z; CHECK(!ftab_init(&z, 0x800000000ull, 0x900000000ull, 0, 1), "a span wider than 48M slots: no table");
      CHECK(!ftab_get(&z, 0x800000000ull) && !ftab_put(&z, 0x800000000ull, (FtFn)lf_0), "no table: get and put do nothing"); }
    pthread_t th[8];
    for (long i = 0; i < 8; i++) pthread_create(&th[i], 0, w1, (void *)i);
    for (int i = 0; i < 8; i++) pthread_join(th[i], 0);
    printf("1. the table alone: 8 threads x 2,000,000 random lookups and fills checked against a search\n");
    // 2.
    setenv("TOTK_DISPATCH_TABLE", "1", 1);
    dispatch_init();
    CHECK(g_ftab.slot != NULL, "rt_dispatch's table is on for neighbouring modules");
    CHECK(flat[0].slot == NULL, "the per-module index table is not made when the function table is on");
    unsigned long long v0[3], v1[3], v2[3];
    rt_dispatch_stats(v0);
    Cpu c; memset(&c, 0, sizeof c);
    long wrong = 0;
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < nall; i++) { c.pc = all[i]; c.x[0] = i; rt_dispatch(&c); wrong += c.x[0] != expect(i, allk[i]); }
        if (pass == 0) rt_dispatch_stats(v1);
    }
    rt_dispatch_stats(v2);
    CHECK(wrong == 0, "every lifted function reached through rt_dispatch (%ld wrong)", wrong);
    CHECK(v1[0] - v0[0] == (unsigned long long)nall && v1[1] - v0[1] == (unsigned long long)nall,
          "the first pass: each of the %d functions took the slow path once and went into the table (%llu, %llu)", nall,
          v1[0] - v0[0], v1[1] - v0[1]);
    CHECK(v2[0] == v1[0] && v2[1] == v1[1], "later passes: no slow path at all (%llu more)", v2[0] - v1[0]);
    uint64_t h = hle_register("h7", host_7);
    for (int pass = 0; pass < 3; pass++) { c.pc = h; c.x[0] = 3; rt_dispatch(&c); CHECK(c.x[0] == 307, "host function, pass %d", pass); }
    rt_dispatch_stats(v1);
    CHECK(v1[0] - v2[0] == 1 && v1[1] == v2[1], "a host function: the slow path once, then the per-thread cache (not the table)");
    for (long i = 0; i < 8; i++) pthread_create(&th[i], 0, w2, (void *)i);
    for (int i = 0; i < 8; i++) pthread_join(th[i], 0);
    printf("2. through rt_dispatch: %d lifted functions in 3 modules, 3 passes, a host function, 8 threads x 300,000 calls\n", nall);
    double tab[3], cache[3]; int nt[3] = {512, 8192, 65536};
    for (int k = 0; k < 3; k++) tab[k] = bench(nt[k], 7 + k);
    setenv("TOTK_DISPATCH_TABLE", "0", 1);
    dispatch_init();
    CHECK(g_ftab.slot == NULL, "TOTK_DISPATCH_TABLE=0: no table");
    memset(dcache, 0, sizeof dcache);
    wrong = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < nall; i++) { c.pc = all[i]; c.x[0] = i; rt_dispatch(&c); wrong += c.x[0] != expect(i, allk[i]); }
    CHECK(wrong == 0, "TOTK_DISPATCH_TABLE=0: the same results through the per-thread cache (%ld wrong)", wrong);
    for (int k = 0; k < 3; k++) cache[k] = bench(nt[k], 7 + k);
    for (int k = 0; k < 3; k++)
        printf("info 3. calls to %5d different functions in random order: %.2f ns a call with the table, %.2f ns with the per-thread cache only\n",
               nt[k] < nall ? nt[k] : nall, tab[k], cache[k]);
    printf(bad ? "dispatch_table: %ld FAILED\n" : "dispatch_table: OK\n", bad);
    return bad != 0;
}
