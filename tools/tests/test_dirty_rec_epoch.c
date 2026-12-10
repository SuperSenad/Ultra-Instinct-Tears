// [UIT 0537] Test of TOTK_DIRTY_REC_EPOCH (src/gfx/nvn/nvn_dirty_win.c): the recording threads' looks (texture checks)
// use the submission's write-watch scan of each range, as the translation thread's do, instead of a write-watch call
// each. A synthetic model: 32 ranges of 4 MiB, 1024 textures of 64 KiB, the game writing pages of some textures before
// each submission (and, in the race rounds, while it is recorded); each texture is checked once a submission by one of
// four threads (the translation thread, nvn_dirty_epoch_begin, and three recording threads), and "uploaded again" (its
// pages' versions copied) when found changed.
//  1. every write made before a submission began is in the texture after that submission's check, with the setting
//     off and on; a broken rule (ranges marked scanned without a scan) is caught by the same check
//  2. after quiet submissions no write is lost (every texture holds the newest versions)
//  3. write-watch calls of the looks by kind of thread, off and on (synthetic: the call's system cost is not modelled)
// cc -O2 -pthread -Isrc tools/tests/test_dirty_rec_epoch.c -o /tmp/t && /tmp/t
#include "../../src/gfx/nvn/nvn_dirty_win.c"
#include <stdio.h>
#include <sys/mman.h>

enum { NR = 32, RSZ = 4 << 20, NT = 1024, TSZ = 64 << 10, TPG = TSZ / 4096, NPG = NR * (RSZ / 4096), NREC = 3 };
static uint8_t *mem;
static pthread_mutex_t g_os = PTHREAD_MUTEX_INITIALIZER;   // the fake OS: watch bits and page versions
static uint8_t w_bit[NPG];
static uint32_t ver[NPG], ver_epoch[NPG];
static uint32_t snapv[NT][TPG];
static uint64_t tstamp[NT];
static int owner[NT];
int plat_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, int max, uint64_t *page) {
    *page = 4096;
    if (addr < (uint64_t)(uintptr_t)mem || addr >= (uint64_t)(uintptr_t)mem + (uint64_t)NR * RSZ) return 0;   // the probe
    int n = 0;
    pthread_mutex_lock(&g_os);
    size_t p0 = (addr - (uint64_t)(uintptr_t)mem) / 4096, p1 = p0 + size / 4096;
    for (size_t p = p0; p < p1 && p < NPG; p++)
        if (w_bit[p]) { if (n < max) pages[n++] = (uint64_t)(uintptr_t)mem + p * 4096; w_bit[p] = 0; }   // reset as reported
    pthread_mutex_unlock(&g_os);
    return n;
}
static void game_write(size_t p) { pthread_mutex_lock(&g_os); ver[p]++; w_bit[p] = 1; pthread_mutex_unlock(&g_os); }
static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)
static size_t tex_page(int t) { return (size_t)(t / (NT / NR)) * (RSZ / 4096) + (size_t)(t % (NT / NR)) * TPG; }

static void check_tex(int t) {   // vkb_tex_stale + the upload (the look's stamp, then the bytes)
    uint8_t *a = mem + tex_page(t) * 4096;
    if (!nvn_dirty_since(a, TSZ, tstamp[t])) return;
    tstamp[t] = nvn_dirty_last_stamp();
    pthread_mutex_lock(&g_os);
    for (int i = 0; i < TPG; i++) snapv[t][i] = ver[tex_page(t) + i];
    pthread_mutex_unlock(&g_os);
}
static pthread_barrier_t g_go, g_done;
static _Atomic int g_quit, g_racing;
static void *recorder(void *arg) {
    int me = (int)(intptr_t)arg;
    nvn_dirty_thread_recorder();
    for (;;) {
        pthread_barrier_wait(&g_go);
        if (atomic_load(&g_quit)) return NULL;
        for (int t = 0; t < NT; t++) if (owner[t] == me) check_tex(t);
        pthread_barrier_wait(&g_done);
    }
}
static void *racer(void *arg) {   // writes while the submission is recorded
    (void)arg;
    uint64_t r = 12345;
    while (!atomic_load(&g_quit)) {
        if (!atomic_load(&g_racing)) { sched_yield(); continue; }
        r ^= r << 13; r ^= r >> 7; r ^= r << 17;
        game_write((size_t)(tex_page((int)(r % NT)) + (r >> 32) % TPG));
    }
    return NULL;
}
static int broken;   // 1: the ranges are marked scanned in the new epoch without a scan (must be caught)
static int submission(int writes, int race) {   // the number of texture pages behind a write made before it began
    for (int k = 0; k < writes; k++) { int t = (int)(rnd() % NT); int n = 1 + (int)(rnd() % 3); for (int j = 0; j < n; j++) game_write(tex_page(t) + rnd() % TPG); }
    pthread_mutex_lock(&g_os); memcpy(ver_epoch, ver, sizeof ver); pthread_mutex_unlock(&g_os);
    nvn_dirty_epoch_begin();
    if (broken) for (int i = 0; i < NR; i++) atomic_store(&g_r[i].epoch, nvn_dirty_epoch_now());
    for (int t = 0; t < NT; t++) owner[t] = (int)(rnd() % (NREC + 1));
    atomic_store(&g_racing, race);
    pthread_barrier_wait(&g_go);
    for (int t = 0; t < NT; t++) if (owner[t] == NREC) check_tex(t);   // the translation thread's own chunks
    pthread_barrier_wait(&g_done);
    atomic_store(&g_racing, 0);
    int behind = 0;
    for (int t = 0; t < NT; t++) for (int i = 0; i < TPG; i++) behind += snapv[t][i] < ver_epoch[tex_page(t) + i];
    return behind;
}
static void reset_all(void) {   // the same start for each run
    for (int t = 0; t < NT; t++) { tstamp[t] = 0; memset(snapv[t], 0, sizeof snapv[t]); }
}
int main(void) {
    mem = mmap((void *)0x0800000000ull, (size_t)NR * RSZ, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mem == MAP_FAILED) { printf("no memory for the model\n"); return 1; }
    for (int i = 0; i < NR; i++) nvn_dirty_add_range(mem + (size_t)i * RSZ, RSZ);
    CHECK(rec_epoch_on() == 1, "TOTK_DIRTY_REC_EPOCH is not on by default");
    pthread_barrier_init(&g_go, NULL, NREC + 1);
    pthread_barrier_init(&g_done, NULL, NREC + 1);
    pthread_t th[NREC], rc;
    for (int i = 0; i < NREC; i++) pthread_create(&th[i], NULL, recorder, (void *)(intptr_t)i);
    pthread_create(&rc, NULL, racer, NULL);
    double calls[2][LK_N], looks[2][LK_N];
    for (int mode = 0; mode < 2; mode++) {
        atomic_store(&rec_epoch_v, mode);
        rs = 0x1234567ull;
        reset_all();
        submission(0, 0);   // the first uploads
        uint64_t a[12], b[12];
        nvn_dirty_look_stats(a);
        int behind = 0;
        enum { ROUNDS = 200 };
        for (int r = 0; r < ROUNDS; r++) behind += submission(40, 0);
        nvn_dirty_look_stats(b);
        CHECK(behind == 0, "mode %d: %d texture pages behind a write made before their submission", mode, behind);
        for (int k = 0; k < LK_N; k++) { calls[mode][k] = (double)(b[4 * k + 2] - a[4 * k + 2]) / ROUNDS; looks[mode][k] = (double)(b[4 * k] - a[4 * k]) / ROUNDS; }
        int rb = 0;   // writes while recording: the next submissions catch them
        for (int r = 0; r < 100; r++) rb += submission(40, 1);
        CHECK(rb == 0, "mode %d with writes while recording: %d pages behind a write made before their submission", mode, rb);
        submission(0, 0); submission(0, 0);
        int stale = 0;
        for (int t = 0; t < NT; t++) for (int i = 0; i < TPG; i++) stale += snapv[t][i] != ver[tex_page(t) + i];
        CHECK(stale == 0, "mode %d: %d texture pages never got the newest write", mode, stale);
    }
    {   // the check itself catches a rule that skips the scan
        atomic_store(&rec_epoch_v, 1);
        broken = 1;
        int behind = submission(40, 0);
        broken = 0;
        CHECK(behind > 0, "a broken rule (no scan in the epoch) was not caught");
        submission(0, 0);
    }
    atomic_store(&g_quit, 1);
    pthread_barrier_wait(&g_go);
    for (int i = 0; i < NREC; i++) pthread_join(th[i], NULL);
    pthread_join(rc, NULL);
    printf("write-watch calls of the looks a submission (%d textures checked, %d ranges; synthetic): off: translation %.1f, recording threads %.1f; "
           "on: translation %.1f, recording threads %.1f (looks: %.1f / %.1f)\n", NT, NR, calls[0][LK_TRANS], calls[0][LK_REC], calls[1][LK_TRANS], calls[1][LK_REC],
           looks[1][LK_TRANS], looks[1][LK_REC]);
    CHECK(calls[1][LK_REC] < calls[0][LK_REC], "the setting made no fewer calls");
    CHECK(calls[1][LK_TRANS] + calls[1][LK_REC] <= NR, "more than one call per range a submission with the setting on");
    printf(fails ? "FAILED (%d)\n" : "all passed\n", fails);
    return fails != 0;
}
