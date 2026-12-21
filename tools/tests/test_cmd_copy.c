/* [UIT 0461] Box test of the faster command list copies in src/gfx/nvn/hle_nvn.c (TOTK_CMD_COPY_FAST), on made-up command
 * lists (no game data). hle_nvn.c is included and built for Linux; the rest of the renderer is not linked (nothing here
 * reaches it).
 *   cc -O1 -w -fno-pic -no-pie -include tools/tests/hle_nvn_linux.h -Isrc/gfx -Isrc/gfx/nvn -Isrc/gfx/nvn/include -Isrc/gfx/compat -Isrc -I<zstd.h> tools/tests/test_cmd_copy.c -Wl,--unresolved-symbols=ignore-all -lm -lpthread -o /tmp/t/cmdcopy && /tmp/t/cmdcopy
 * 1. the probes already in hle_nvn.c: inline bulk copy vs record by record (bytes, accounting, nesting, lifetime), and
 *    handles sharing command storage;
 * 2. random command lists (small and over 32 KiB, called lists nested three deep, CallCommands and CopyCommands, several
 *    handles per call): the caller recorded with the one-piece copy is byte for byte and in every count the caller recorded
 *    record by record, before and after its EndRecording, and an operation after the call fixes up its hardware size alike;
 * 3. every copied (small) recording: the one-piece copy (flatten_contig) is the old flatten_recording's bytes and header;
 * 4. AddControlMemory over random ranges of a large, sparse area (pages that share a slot of the page index included):
 *    with the page index the copies released are exactly those the full page walk releases, and the index matches a
 *    recount of the buckets after every step;
 * 5. the check catches a broken copy: one flipped byte in the one-piece copy (the probe's negative) is reported;
 * each with TOTK_CMD_NOCOPY on (the default) and off, in its own process; TOTK_CMD_COPY_FAST=0 turns all three off.
 * Prints the time of each copy for information only (made-up lists: not a measure of the game). */
#include "../../src/gfx/nvn/hle_nvn.c"
#include "../../src/gfx/nvn/nvn_names.gen.c"
#include <sys/wait.h>
#include <time.h>

const nvn_impl *nvn_registry_impls(unsigned *n) { *n = 0; return NULL; }   /* (the registry is a Windows PE section) */
int totk_life_on(void) { return 0; }
/* [UIT 0543] the counters of uit_prof.c that CallCommands / CopyCommands look at since [UIT 0526]: off (without them this
   test crashed at address 0, as unresolved symbols are allowed) */
int uit_cp_level = 0;

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(uint32_t n) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng % n); }
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static uint8_t commands[4096];
static pool_t pool = {.mem = commands};
static void cb_init(NVNcommandBuffer *c, void *ctl, size_t n) {
    h_nvnCommandBufferInitialize(c, NULL);
    h_nvnCommandBufferAddControlMemory(c, ctl, n);
    h_nvnCommandBufferAddCommandMemory(c, (NVNmemoryPool *)&pool, 0, sizeof commands);
}
/* one random command; the same seed gives the same commands */
static void random_op(NVNcommandBuffer *c, uint32_t r, uint32_t big) {
    static uint64_t payload[512];
    for (unsigned i = 0; i < 512; i++) payload[i] = 0xC0DE000000000000ull + i;
    switch (r % 6) {
        case 0: h_nvnCommandBufferSetScissor(c, (int)r, (int)(r >> 3), 64, 32); break;
        case 1: h_nvnCommandBufferUpdateUniformBuffer(c, 0x10000, 4096, (ptrdiff_t)(r % 64) * 16, 8 * (1 + (r >> 4) % (big ? 64 : 24)), payload); break;
        case 2: h_nvnCommandBufferCopyBufferToBuffer(c, 0x2000 + r, 0x8000, 64 + r % 1000, 0); break;
        case 3: h_nvnCommandBufferResetCounter(c, (NVNcounterType)(r % 5)); break;
        case 4: h_nvnCommandBufferReportCounter(c, (NVNcounterType)(r % 5), 0x9000 + 16 * (r % 32)); break;
        default: h_nvnCommandBufferSetRasterizerDiscard(c, r & 1); break;
    }
}
/* after EndRecording of a copied recording: the old flatten_recording of the same recording is the same copy */
static void check_flatten(cmd_t *o, NVNcommandHandle h) {
    if (!o->seg) return;   /* became the handle without a copy ([UIT 0385]) */
    const uint8_t *start = o->seg + (cmd_nocopy_on() ? sizeof(copy_prefix) : 0);
    uint8_t *ref = flatten_recording(start);
    const copy_prefix *a = copy_of(h), *b = copy_of((NVNcommandHandle)(uintptr_t)ref);
    size_t n = (size_t)(o->cur - start);
    CHECK((const uint8_t *)(uintptr_t)h != start);
    CHECK(!memcmp((const void *)(uintptr_t)h, ref, n));
    CHECK(a->magic == b->magic && a->body_bytes == b->body_bytes && a->last_size == b->last_size && a->has_call == b->has_call && a->queued == b->queued && a->made_at == b->made_at);
    copy_prefix *rp = (copy_prefix *)ref - 1;
    g_copy_bytes -= malloc_size(rp);
    free(rp);
}

static NVNcommandHandle pool_h[64]; static int npool_h;
static uint8_t ctl_mem[8][4096];
static double t_call[2]; static uint64_t n_call[2];

static void random_lists(int rounds) {
    NVNcommandBuffer rec, ca, cb;
    cb_init(&rec, ctl_mem[0], sizeof ctl_mem[0]);
    cb_init(&ca, ctl_mem[1], sizeof ctl_mem[1]);
    cb_init(&cb, ctl_mem[2], sizeof ctl_mem[2]);
    unsigned flattened = 0, nocopy = 0, compared = 0;
    for (int round = 0; round < rounds; round++) {
        /* a list to call: random commands, sometimes over 32 KiB, sometimes calling earlier lists */
        if (npool_h == 64 || round % 16 == 0) {   /* the control memory comes back: its copies go */
            h_nvnCommandBufferAddControlMemory(&rec, ctl_mem[0], sizeof ctl_mem[0]);
            h_nvnCommandBufferAddControlMemory(&ca, ctl_mem[1], sizeof ctl_mem[1]);
            h_nvnCommandBufferAddControlMemory(&cb, ctl_mem[2], sizeof ctl_mem[2]);
            npool_h = 0;
        }
        h_nvnCommandBufferBeginRecording(&rec);
        uint32_t big = rnd(5) == 0, nops = big ? 300 + rnd(1200) : rnd(30);
        for (uint32_t i = 0; i < nops; i++) {
            NVNcommandHandle hh = npool_h && rnd(20) == 0 ? pool_h[rnd(npool_h)] : 0;
            if (hh && copy_of(hh)->body_bytes < (16u << 10)) { if (rnd(2)) h_nvnCommandBufferCallCommands(&rec, 1, &hh); else h_nvnCommandBufferCopyCommands(&rec, 1, &hh); }
            else random_op(&rec, rnd(1u << 30), big);
        }
        NVNcommandHandle h = h_nvnCommandBufferEndRecording(&rec);
        if (CB(&rec)->seg) flattened++; else nocopy++;
        check_flatten(CB(&rec), h);
        pool_h[npool_h++] = h;
        /* the caller, both ways: the same commands, then one to four handles per call */
        uint64_t seed = rng;
        for (int mode = 0; mode < 2; mode++) {
            rng = seed;
            NVNcommandBuffer *c = mode ? &cb : &ca;
            atomic_store(&g_inline_bulk_on, mode);
            h_nvnCommandBufferBeginRecording(c);
            uint32_t k = rnd(6);
            for (uint32_t i = 0; i < k; i++) random_op(c, rnd(1u << 30), 0);
            NVNcommandHandle hs[4]; int nh = 1 + (int)rnd(4);
            for (int i = 0; i < nh; i++) hs[i] = pool_h[rnd(npool_h)];
            double t0 = now_s();
            if (rnd(3)) h_nvnCommandBufferCallCommands(c, nh, hs); else h_nvnCommandBufferCopyCommands(c, nh, hs);
            t_call[mode] += now_s() - t0; n_call[mode]++;
            if (rnd(2)) random_op(c, rnd(1u << 30), 0);
        }
        cmd_t *a = CB(&ca), *b = CB(&cb);
        size_t used = (size_t)(a->cur - a->seg);
        CHECK((size_t)(b->cur - b->seg) == used && !memcmp(a->seg, b->seg, used));
        CHECK(a->cmd_used == b->cmd_used && a->hw_used == b->hw_used && a->last_rec == b->last_rec);
        hw_fix(a, 12 + 4 * (round % 3)); hw_fix(b, 12 + 4 * (round % 3));
        CHECK(a->hw_used == b->hw_used && a->last_rec == b->last_rec);
        NVNcommandHandle ha = h_nvnCommandBufferEndRecording(&ca); check_flatten(a, ha);
        NVNcommandHandle hb = h_nvnCommandBufferEndRecording(&cb); check_flatten(b, hb);
        const copy_prefix *pa = copy_of(ha), *pb = copy_of(hb);
        CHECK(pa->body_bytes == pb->body_bytes && pa->last_size == pb->last_size && !memcmp((const void *)(uintptr_t)ha, (const void *)(uintptr_t)hb, pa->body_bytes + 16));
        if (npool_h < 64 && rnd(4) == 0 && pb->body_bytes < (48u << 10)) pool_h[npool_h++] = hb;   /* a caller called in turn: nesting (kept small) */
        compared++;
    }
    atomic_store(&g_inline_bulk_on, 1);
    printf("random lists: %u callers compared both ways, %u recordings copied in one piece and checked, %u without a copy\n", compared, flattened, nocopy);
    printf("  calls: record by record %.2f us, one piece %.2f us on average\n", t_call[0] / n_call[0] * 1e6, t_call[1] / n_call[1] * 1e6);
    for (int i = 0; i < 3; i++) { NVNcommandBuffer *c = i == 0 ? &rec : i == 1 ? &ca : &cb; h_nvnCommandBufferAddControlMemory(c, ctl_mem[i], sizeof ctl_mem[i]); h_nvnCommandBufferFinalize(c); }
}

/* the page index against a recount, and release against the full walk */
static void check_index(void) {
    static uint32_t count[CBK_LIVE_N];
    memset(count, 0, sizeof count);
    for (size_t k = 0; k < g_cbk_cap; k++) if (g_cbk[k].used && g_cbk[k].n) count[g_cbk[k].page & (CBK_LIVE_N - 1)]++;
    CHECK(!memcmp(count, g_cbk_live, sizeof count));
}
static size_t copies_in(uintptr_t lo, uintptr_t hi) {
    size_t n = 0;
    for (size_t k = 0; k < g_cbk_cap; k++) if (g_cbk[k].used) for (uint32_t i = 0; i < g_cbk[k].n; i++) { const cmd_copy *c = &g_cbk[k].v[i]; n += c->ctl_lo < hi && lo < c->ctl_hi; }
    return n;
}
static void release_index(void) {
    /* 600 MiB of address space, not touched (no stamps are written with the translation thread, the default here):
       pages 256 MiB apart share a slot of the index */
    size_t span = (size_t)600 << 20;
    uint8_t *area = malloc(span);   /* (glibc maps it; untouched pages take no memory) */
    CHECK(area != NULL);
    if (!area) return;
    NVNcommandBuffer c; cb_init(&c, area, 4096);
    unsigned released = 0, steps = 0; double t_skip = 0, t_full = 0; uint64_t n_skip = 0, n_full = 0;
    for (int step = 0; step < 4000; step++) {
        size_t off = (size_t)rnd((uint32_t)(span >> 12)) << 12, n = 64 + ((size_t)rnd(64) << 12);
        if (rnd(4) == 0) off = ((size_t)rnd(2) << 28) + ((size_t)rnd(16) << 12);   /* the same few slots, 256 MiB apart */
        if (off + n > span) off = span - n;
        if (rnd(3)) {   /* a few recordings into this control memory */
            h_nvnCommandBufferAddControlMemory(&c, area + off, n);
            for (uint32_t r = rnd(6); r; r--) { h_nvnCommandBufferBeginRecording(&c); random_op(&c, rnd(1000), 0); (void)h_nvnCommandBufferEndRecording(&c); }
        } else {   /* given to another command buffer: the copies there go, and only those */
            uintptr_t lo = (uintptr_t)(area + off), hi = lo + n;
            size_t before = g_ncopies, inside = copies_in(lo, hi);
            int fast = step & 1;
            atomic_store(&g_cmd_copy_fast, fast);
            double t0 = now_s();
            release_copies(lo, hi);
            if (fast) t_skip += now_s() - t0, n_skip++; else t_full += now_s() - t0, n_full++;
            atomic_store(&g_cmd_copy_fast, 1);
            CHECK(g_ncopies == before - inside && copies_in(lo, hi) == 0);
            released += (unsigned)inside; steps++;
        }
        if (step % 50 == 0) check_index();
    }
    check_index();
    printf("page index: %u releases, %u copies released, index matched the buckets; release with the index %.2f us, full walk %.2f us on average\n",
           steps, released, n_skip ? t_skip / n_skip * 1e6 : 0, n_full ? t_full / n_full * 1e6 : 0);
    {   /* negative: an index that misses a page leaves its copies behind, and the check sees it */
        h_nvnCommandBufferAddControlMemory(&c, area + 4096, 4096);
        h_nvnCommandBufferBeginRecording(&c); random_op(&c, 5, 0); (void)h_nvnCommandBufferEndRecording(&c);
        uintptr_t lo = (uintptr_t)(area + 4096), hi = lo + 4096;
        uint32_t *slot = &g_cbk_live[(lo >> COPY_PAGE_SHIFT) & (CBK_LIVE_N - 1)], keep = *slot;
        *slot = 0;
        release_copies(lo, hi);
        int seen = copies_in(lo, hi) != 0;
        *slot = keep;
        CHECK(seen);
        printf("negative: a page missing from the index %s\n", seen ? "leaves its copy (seen)" : "was NOT seen");
        release_copies(lo, hi);
        CHECK(copies_in(lo, hi) == 0);
    }
    h_nvnCommandBufferAddControlMemory(&c, area, span);   /* everything goes */
    CHECK(copies_in((uintptr_t)area, (uintptr_t)area + span) == 0);
    check_index();
    h_nvnCommandBufferFinalize(&c);
    free(area);
}

/* the comparison sees a broken one-piece copy */
static void negative(void) {
    NVNcommandBuffer rec, ca, cb;
    cb_init(&rec, ctl_mem[3], sizeof ctl_mem[3]); cb_init(&ca, ctl_mem[4], sizeof ctl_mem[4]); cb_init(&cb, ctl_mem[5], sizeof ctl_mem[5]);
    h_nvnCommandBufferBeginRecording(&rec);
    for (int i = 0; i < 20; i++) random_op(&rec, (uint32_t)i * 7919u, 0);
    NVNcommandHandle h = h_nvnCommandBufferEndRecording(&rec);
    atomic_store(&g_inline_bulk_on, 0); h_nvnCommandBufferBeginRecording(&ca); h_nvnCommandBufferCallCommands(&ca, 1, &h);
    atomic_store(&g_inline_bulk_on, 1); g_inline_bulk_negative = 1; h_nvnCommandBufferBeginRecording(&cb); h_nvnCommandBufferCallCommands(&cb, 1, &h);
    g_inline_bulk_negative = 0;
    size_t used = (size_t)(CB(&ca)->cur - CB(&ca)->seg);
    int same = (size_t)(CB(&cb)->cur - CB(&cb)->seg) == used && !memcmp(CB(&ca)->seg, CB(&cb)->seg, used);
    CHECK(!same);
    printf("negative: a flipped byte in the one-piece copy %s\n", same ? "was NOT seen" : "is seen");
    (void)h_nvnCommandBufferEndRecording(&ca); (void)h_nvnCommandBufferEndRecording(&cb);
    NVNcommandBuffer *all[3] = {&rec, &ca, &cb};
    for (int i = 0; i < 3; i++) { h_nvnCommandBufferAddControlMemory(all[i], ctl_mem[3 + i], sizeof ctl_mem[3]); h_nvnCommandBufferFinalize(all[i]); }
}

static int run(const char *nocopy) {
    fflush(stdout);
    pid_t pid = fork();
    if (!pid) {
        if (nocopy) setenv("TOTK_CMD_NOCOPY", nocopy, 1);
        printf("-- TOTK_CMD_NOCOPY=%s\n", nocopy ? nocopy : "(default, on)");
        CHECK(cmd_copy_fast() == 1 && inline_bulk_on() == 1);   /* the default */
        dm_nvn_probe_inline_bulk();
        dm_nvn_probe_commands();
        random_lists(3000);
        release_index();
        negative();
        fflush(stdout);
        _exit(fails ? 1 : 0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    if (!(WIFEXITED(st) && WEXITSTATUS(st) == 0)) printf("FAIL TOTK_CMD_NOCOPY=%s: %s %d\n", nocopy ? nocopy : "-", WIFEXITED(st) ? "exit" : "signal", WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st));
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    int ok = run(NULL);
    ok &= run("0");
    /* TOTK_CMD_COPY_FAST=0: the old ways; the old developer switch TOTK_INLINE_BULK no longer matters */
    fflush(stdout);
    pid_t pid = fork();
    if (!pid) {
        setenv("TOTK_CMD_COPY_FAST", "0", 1);
        setenv("TOTK_INLINE_BULK", "1", 1);
        CHECK(cmd_copy_fast() == 0 && inline_bulk_on() == 0);
        _exit(fails ? 1 : 0);
    }
    int st = 0; waitpid(pid, &st, 0); ok &= WIFEXITED(st) && WEXITSTATUS(st) == 0;
    printf(ok ? "cmd copy: all ok\n" : "cmd copy: FAILED\n");
    return !ok;
}
