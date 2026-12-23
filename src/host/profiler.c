// Sampling CPU profiler for development (TOTK_PROF=<start s>:<seconds>[:<report path>]). A host thread wakes about
// 1000 times a second, suspends every other thread of the process in turn, reads its instruction pointer and resumes
// it. At the end the samples are mapped to functions through the PDB (dbghelp) and a report is written:
//   - self samples per function (recompiled game functions f_<guest address> also get the guest symbol, if any);
//   - per thread: busy share and its top functions.
// A thread that is blocked in the kernel (waits, sleeps) reports an ntdll address: those count as waiting.
// Suspending threads costs a few microseconds each; at 1 kHz it slows the game by about a percent.
// [UIT 0147] TOTK_PROF_GAME=1 (launcher: Advanced > Developer: profiling+ > Find the slowest code): the same sampler
// without numbers to type: it starts 30 s after launch, samples until the game closes and every 5 minutes writes the
// report so far (diag\profile.txt, its full path in the log) and a short top list into the log itself, so a crash or
// a killed process still leaves the last one. The game's own threads are marked (runtime_profiler_guest_thread), and
// the busiest one is reported as "the game's main thread". Without the PDB, a recompiled function is still named
// exactly: its start (the unwind table, .pdata) is looked up among the dispatch table's functions.
// [UIT 0363] Closing the game writes a final report (runtime_profiler_stop early in the window's exit, then
// runtime_profiler_finish waits for it, at most a few seconds): the last minutes since the previous 5-minute report
// are no longer lost. Reports go to <path>.tmp first and replace the file whole, so a report cut short by the process
// ending never leaves a half-written profile. "passes a second" uses the time actually sampled.
// [UIT 0363] "The game's main thread" is the game-code thread with the most samples in recompiled game code (f_...),
// picked once and kept in every later report while that thread lives. It was the game-code thread with the most
// running samples of any kind, re-picked in every report, so it could switch to the GPU submit thread (busy in the
// driver and the runtime) between reports.
// [UIT 0521] Two more lists in every report, both from the PDB's line table: the hot source lines of the 12 busiest
// functions outside the recompiled game code, and the time in DLLs by DLL function and the executable's call site (the
// driver's time and each memcmp / memcpy, by the line that called it). And the Shift+F8 benchmark's window on its own:
// the samples taken while a benchmark runs also go to <report>-bench<N>.txt, written when it ends, with its top lists
// in the log as "[prof] [benchmark window]" lines (a 5-minute session report mixes in loading and menus).
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

const char *rt_host_fn_name(uint64_t pc, uint64_t *offset);   // runtime/dispatch.c: nearest recompiled function

#define MAX_THREADS 128
#define TABLE (1u << 20)   // open addressing: rip -> count (per thread)

typedef struct { uint64_t rip; uint32_t count; uint16_t thread; } Slot;
// [UIT 0521] a DLL function (its start, from the DLL's unwind table) and the game executable's return address it was
// called from: which of the renderer's calls is the driver, which memcmp or memcpy (the per-thread "time in DLLs" list
// tells only the caller, of all DLL functions together)
#define PAIRS (1u << 16)
typedef struct { uint64_t callee, site; uint32_t count; } Pair;
// [UIT 0521] the samples of one report: the whole session, or only the Shift+F8 benchmark's window
typedef struct {
    Slot *table;
    Pair *pairs;
    uint64_t samples_total, samples_lost;
    uint64_t thread_samples[MAX_THREADS], thread_wait[MAX_THREADS];
} Set;
static Set g_all, g_bench;
static int g_bench_on;   // [UIT 0521] the sampler's pass is inside a benchmark (uit_bench_running)
int uit_bench_running(void);   // bench_live.c (window thread; read here once per pass)
static DWORD tids[MAX_THREADS];
static unsigned nthreads;
static HMODULE ntdll, win32u;
static double period_s;   // [UIT 0147] > 0: a report every period_s seconds (TOTK_PROF_GAME)
#define MAX_GUEST 256
static volatile LONG guest_tids[MAX_GUEST], nguest;   // [UIT 0147] threads that run game code (threads.c)
static volatile LONG armed;
static HANDLE stop_ev, done_ev;   // [UIT 0363] the game is closing: write the final report / it is written
static DWORD main_tid;   // [UIT 0363] the game's main thread once picked (0: not yet)
void runtime_profiler_guest_thread(void) {
    if (!armed) return;
    LONG i = InterlockedIncrement(&nguest) - 1;
    if (i < MAX_GUEST) guest_tids[i] = (LONG)GetCurrentThreadId();
}
static int is_guest(DWORD tid) {
    LONG n = nguest < MAX_GUEST ? nguest : MAX_GUEST;
    for (LONG i = 0; i < n; i++) if ((DWORD)guest_tids[i] == tid) return 1;
    return 0;
}
// The thread's description (SetThreadDescription; Windows 10 1607+), as UTF-8; "" when it has none
static void thread_label(DWORD tid, char *out, size_t n) {
    *out = 0;
    typedef HRESULT(WINAPI * Get)(HANDLE, PWSTR *);
    static Get get;
    static int looked;
    if (!looked++) get = (Get)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription");
    if (!get) return;
    HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
    if (!h) return;
    PWSTR w = NULL;
    if (SUCCEEDED(get(h, &w)) && w) {
        if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL)) *out = 0;
        LocalFree(w);
    }
    CloseHandle(h);
}
static uint64_t ntdll_lo, ntdll_hi, win32u_lo, win32u_hi, exe_lo, exe_hi;
// [UIT 0533] sym_check: whether dbghelp has the game executable's own PDB
static int exe_pdb = -1;   // -1 not checked, 0 no matching PDB, 1 the PDB
static char exe_sym_note[MAX_PATH + 160];
#define VIA (1ull << 63)   // a table key with this bit: the game executable's function that called into a DLL
#define WAIT (1ull << 62)  // ... or into a kernel wait
#define WAIT4 (1ull << 61) // ... the fourth such function up the stack of a wait
#define FLAGS (VIA | WAIT | WAIT4)

static void module_range(HMODULE m, uint64_t *lo, uint64_t *hi) {
    if (!m) return;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((char *)m + ((IMAGE_DOS_HEADER *)m)->e_lfanew);
    *lo = (uint64_t)(uintptr_t)m;
    *hi = *lo + nt->OptionalHeader.SizeOfImage;
}

static unsigned thread_index(DWORD tid) {
    for (unsigned i = 0; i < nthreads; i++) if (tids[i] == tid) return i;
    if (nthreads == MAX_THREADS) return MAX_THREADS;
    tids[nthreads] = tid;
    return nthreads++;
}

static void add_to(Set *S, uint64_t rip, unsigned t) {
    uint64_t h = (rip * 0x9E3779B97F4A7C15ull ^ t) >> 44;
    for (unsigned k = 0; k < 512; k++) {   // [UIT 0147] bounded: this runs while the thread is suspended
        Slot *s = &S->table[(h + k) & (TABLE - 1)];
        if (s->count && s->rip == rip && s->thread == t) { s->count++; return; }
        if (!s->count) { *s = (Slot){rip, 1, (uint16_t)t}; return; }
    }
    S->samples_lost++;
}
static void add(uint64_t rip, unsigned t) {
    add_to(&g_all, rip, t);
    if (g_bench_on) add_to(&g_bench, rip, t);
}
static void pair_to(Set *S, uint64_t callee, uint64_t site) {
    uint64_t h = ((callee * 0x9E3779B97F4A7C15ull) ^ (site * 0xC2B2AE3D27D4EB4Full)) >> 48;
    for (unsigned k = 0; k < 256; k++) {   // bounded, as add
        Pair *p = &S->pairs[(h + k) & (PAIRS - 1)];
        if (p->count && p->callee == callee && p->site == site) { p->count++; return; }
        if (!p->count) { *p = (Pair){callee, site, 1}; return; }
    }
}
static void pair_add(uint64_t callee, uint64_t site) {
    pair_to(&g_all, callee, site);
    if (g_bench_on) pair_to(&g_bench, callee, site);
}
static void count_sample(unsigned t, int waiting) {
    g_all.thread_samples[t]++; g_all.samples_total++;
    if (waiting) g_all.thread_wait[t]++;
    if (g_bench_on) { g_bench.thread_samples[t]++; g_bench.samples_total++; if (waiting) g_bench.thread_wait[t]++; }
}

// The process's threads, re-listed every 500 ms (a thread snapshot costs milliseconds: listing them on every pass held
// the sampler to ~20 passes a second). Handles stay open between passes.
static HANDLE handles[MAX_THREADS];
static unsigned slot_of[MAX_THREADS], nhandles;
static void list_threads(DWORD self) {
    for (unsigned i = 0; i < nhandles; i++) CloseHandle(handles[i]);
    nhandles = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te = {sizeof te};
    DWORD pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok && nhandles < MAX_THREADS; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
        unsigned t = thread_index(te.th32ThreadID);
        if (t >= MAX_THREADS) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, te.th32ThreadID);
        if (!h) continue;
        handles[nhandles] = h;
        slot_of[nhandles++] = t;
    }
    CloseHandle(snap);
}

// [UIT 0560] TOTK_PROF_TRACE=1 (with the profiler on): every running sample of a Shift+F8 benchmark with its time, thread
// and call chain, and the time of every present, written to <report>-trace<N>.bin (+ .txt: threads and function names)
// when the benchmark ends. The reports above add samples up over many frames; this tells what runs in some frames only
// (work the game does 30 times a second, whatever the frame rate). tools/prof_trace.py reads it.
enum { TR_DEPTH = 14, TR_RECS = 900000, TR_FRAMES = 1 << 16 };
typedef struct { uint32_t t_us; uint16_t thread; uint8_t depth, guest; uint64_t pc[TR_DEPTH]; } TraceRec;
static TraceRec *g_tr;
static uint32_t *g_tr_frame;
static volatile LONG g_tr_nf, g_tr_live;
static unsigned g_tr_n, g_tr_lost;
static uint64_t g_tr_t0;
void runtime_profiler_frame(uint64_t now_ns) {   // the game's present call (fps_unlock.c)
    if (!g_tr_live) return;
    LONG i = InterlockedIncrement(&g_tr_nf) - 1;
    if (i < TR_FRAMES && now_ns >= g_tr_t0) g_tr_frame[i] = (uint32_t)((now_ns - g_tr_t0) / 1000);
}
// Up the stack from ctx: the return addresses in the executable. Recompiled code does not always keep what the unwinder
// needs (a frame register in other use at the sampled instruction), so every step is checked against the thread's stack,
// and trace_add catches a fault that still happens: the chain then ends early.
static __attribute__((noinline)) void trace_walk(TraceRec *r, CONTEXT *ctx, uint64_t lo, uint64_t hi) {
    uint64_t pc = ctx->Rip;
    for (int d = 0; r->depth < TR_DEPTH && d < 64; d++) {
        DWORD64 base;
        PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(pc, &base, NULL);
        uint64_t sp = ctx->Rsp;
        if (sp < lo || sp + 256 > hi) return;
        if (fe) {
            const uint8_t *ui = (const uint8_t *)(uintptr_t)(base + fe->UnwindData);
            if (!(fe->UnwindData & 1) && (ui[3] & 15)) {   // a frame register: its value must be on this stack too
                uint64_t v = (&ctx->Rax)[ui[3] & 15];
                if (v < sp || v + 256 > hi) return;
            }
            void *hd; DWORD64 fr;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, pc, fe, ctx, &hd, &fr, NULL);
        } else { ctx->Rip = *(DWORD64 *)(uintptr_t)sp; ctx->Rsp += 8; }
        pc = ctx->Rip;
        if (!pc || ctx->Rsp <= sp) return;
        if (pc >= exe_lo && pc < exe_hi) r->pc[r->depth++] = pc;
    }
}
static volatile unsigned g_tr_faults;
static CONTEXT g_tr_back;          // where a fault in trace_walk goes on
static volatile DWORD g_tr_walker; // the sampler's thread while it is in trace_walk (0: not in it)
static LONG CALLBACK trace_fault(EXCEPTION_POINTERS *ep) {
    if (!g_tr_walker || GetCurrentThreadId() != g_tr_walker || ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    g_tr_walker = 0;
    g_tr_faults++;
    *ep->ContextRecord = g_tr_back;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static __attribute__((noinline)) void trace_add(const CONTEXT *c0, unsigned t, uint32_t t_us) {   // the thread is suspended
    if (g_tr_n >= TR_RECS) { g_tr_lost++; return; }
    TraceRec *r = &g_tr[g_tr_n++];
    r->t_us = t_us; r->thread = (uint16_t)t; r->guest = (uint8_t)is_guest(tids[t]);
    CONTEXT ctx = *c0;
    r->pc[0] = ctx.Rip; r->depth = 1;
    MEMORY_BASIC_INFORMATION mi;
    if (!VirtualQuery((void *)(uintptr_t)ctx.Rsp, &mi, sizeof mi) || mi.State != MEM_COMMIT) return;
    uint64_t lo = ctx.Rsp, hi = (uint64_t)(uintptr_t)mi.BaseAddress + mi.RegionSize;
    static volatile unsigned before;
    before = g_tr_faults;
    RtlCaptureContext(&g_tr_back);
    if (g_tr_faults != before) return;   // came back here from trace_fault
    g_tr_walker = GetCurrentThreadId();
    trace_walk(r, &ctx, lo, hi);
    g_tr_walker = 0;
}

static void sample_all(void) {
    uint32_t tr_us = g_tr_live ? (uint32_t)((runtime_now_ns() - g_tr_t0) / 1000) : 0;   // [UIT 0560]
    for (unsigned i = 0; i < nhandles; i++) {
        HANDLE h = handles[i];
        if (SuspendThread(h) == (DWORD)-1) continue;   // exited
        CONTEXT ctx = {.ContextFlags = CONTEXT_FULL};
        if (GetThreadContext(h, &ctx)) {
            unsigned t = slot_of[i];
            uint64_t rip = ctx.Rip;
            int waiting = (rip >= ntdll_lo && rip < ntdll_hi) || (rip >= win32u_lo && rip < win32u_hi);
            count_sample(t, waiting);
            if (!waiting) add(rip, t);
            if (!waiting && g_tr_live) trace_add(&ctx, t, tr_us);   // [UIT 0560]
            uint64_t callee = 0;   // [UIT 0521] the DLL function running (its start), for the call-site pairs
            // outside the game executable (a DLL: the GPU driver, the C runtime; or a wait in the kernel): the game
            // executable's functions on the stack, by unwinding - the first (VIA) and, for waits, the fourth (WAIT4:
            // past the pthread wrappers, the code that waits)
            int outside = !(rip >= exe_lo && rip < exe_hi), seen = 0;
            for (int d = 0; outside && d < 48 && rip; d++) {
                DWORD64 base;
                PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(rip, &base, NULL);
                if (!d) callee = fe ? base + fe->BeginAddress : rip;
                if (fe) {
                    void *hd; DWORD64 fr;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, rip, fe, &ctx, &hd, &fr, NULL);
                } else {   // a leaf function: the return address is on top of the stack
                    ctx.Rip = *(DWORD64 *)(uintptr_t)ctx.Rsp;
                    ctx.Rsp += 8;
                }
                rip = ctx.Rip;
                if (!(rip >= exe_lo && rip < exe_hi)) continue;
                seen++;
                if (seen == 1) { add(rip | VIA | (waiting ? WAIT : 0), t); if (!waiting && callee) pair_add(callee, rip); }
                if (!waiting || seen == 4) { if (waiting) add(rip | VIA | WAIT | WAIT4, t); break; }
            }
        }
        ResumeThread(h);
    }
}

typedef struct { uint64_t fn; uint32_t count; uint16_t thread; char *name; uint64_t rip; } Fn;   // rip: [UIT 0521] the sampled address
static int by_fn(const void *a, const void *b) {
    const Fn *x = a, *y = b;
    return x->fn < y->fn ? -1 : x->fn > y->fn ? 1 : 0;
}
static int by_thread_fn(const void *a, const void *b) {
    const Fn *x = a, *y = b;
    if (x->thread != y->thread) return x->thread < y->thread ? -1 : 1;
    return by_fn(a, b);
}
static int by_count(const void *a, const void *b) {
    uint64_t x = ((const Fn *)a)->count, y = ((const Fn *)b)->count;
    return x < y ? 1 : x > y ? -1 : 0;
}
// Adds up runs of equal function (and thread, when per_thread) in a sorted array, in place; returns the new length.
static unsigned fold(Fn *e, unsigned n, int per_thread) {
    unsigned out = 0;
    for (unsigned i = 0; i < n; i++) {
        if (out && e[out - 1].fn == e[i].fn && (!per_thread || e[out - 1].thread == e[i].thread)) e[out - 1].count += e[i].count;
        else e[out++] = e[i];
    }
    return out;
}


// Function start and name of a host address; recompiled functions f_<hex> get the guest symbol as well.
static uint64_t describe(HANDLE proc, uint64_t rip, char *out, size_t n) {
    char buf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
    si->SizeOfStruct = sizeof(SYMBOL_INFO);
    si->MaxNameLen = 255;
    DWORD64 off = 0;
    int in_exe = rip >= exe_lo && rip < exe_hi;
    if ((in_exe && exe_pdb == 0) || !SymFromAddr(proc, rip, &off, si)) {   // [UIT 0533] no PDB: not the nearest export's name
        if (rip >= exe_lo && rip < exe_hi) {   // [UIT 0147] no PDB: the function start from .pdata
            DWORD64 base = 0;
            PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(rip, &base, NULL);
            if (fe) {
                uint64_t start = base + fe->BeginAddress, toff = 0;
                const char *fn = rt_host_fn_name(start, &toff);
                if (fn && !toff) {   // exactly a recompiled function's start
                    uint64_t guest = 0, goff = 0;
                    const char *g = sscanf(fn, "f_%llx", (unsigned long long *)&guest) == 1 ? loader_symbol_at(guest, &goff) : NULL;
                    if (g && !goff) snprintf(out, n, "%s  (%s)", fn, g);
                    else if (g) snprintf(out, n, "%s  (%s+%#llx)", fn, g, (unsigned long long)goff);
                    else snprintf(out, n, "%s", fn);
                } else snprintf(out, n, "exe+%#llx (no PDB name)", (unsigned long long)(start - exe_lo));
                return start;
            }
        }
        HMODULE m = NULL;
        char mod[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)(uintptr_t)rip, &m))
            GetModuleFileNameA(m, mod, sizeof mod);
        const char *base = strrchr(mod, '\\');
        snprintf(out, n, "[%s]", base ? base + 1 : mod);
        return (uint64_t)(uintptr_t)m;
    }
    uint64_t guest = 0;
    const char *g = NULL;
    uint64_t goff = 0;
    if (sscanf(si->Name, "f_%llx", (unsigned long long *)&guest) == 1) g = loader_symbol_at(guest, &goff);
    if (g && !goff) snprintf(out, n, "%s  (%s)", si->Name, g);
    else if (g) snprintf(out, n, "%s  (%s+%#llx)", si->Name, g, (unsigned long long)goff);
    else snprintf(out, n, "%s", si->Name);
    HMODULE m = NULL;   // outside the game's executable: the module too (a DLL's nearest export may not be the function)
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)rip, &m) &&
        m != GetModuleHandleA(NULL)) {
        char mod[MAX_PATH] = "?";
        GetModuleFileNameA(m, mod, sizeof mod);
        const char *base = strrchr(mod, '\\');
        size_t l = strlen(out);
        snprintf(out + l, n - l, "  [%s]", base ? base + 1 : mod);
    }
    return si->Address;
}


// [UIT 0359] The game files that are candidates for -O0 and how setup built them: build/o0-files.txt from
// tools/build_game.py, one "<file stem> <O0|O1>" per line (main_966 O0).
#define O0_MAX 256
static struct { char stem[48]; char level[4]; } o0_files[O0_MAX];
static unsigned o0_count;
static void o0_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[128];
    while (o0_count < O0_MAX && fgets(line, sizeof line, f)) {
        char stem[48], level[4];
        if (sscanf(line, "%47s %3s", stem, level) != 2) continue;
        memcpy(o0_files[o0_count].stem, stem, sizeof stem);
        memcpy(o0_files[o0_count++].level, level, sizeof level);
    }
    fclose(f);
}
static const char *o0_level(const char *stem, size_t len) {
    for (unsigned i = 0; i < o0_count; i++)
        if (strlen(o0_files[i].stem) == len && !memcmp(o0_files[i].stem, stem, len)) return o0_files[i].level;
    return NULL;
}
// "  {main_966.c, -O0}": the source file of a function in the executable (the PDB's line table) and, for the -O0
// candidates, the level it was built at ("-O1, normally -O0" when setup's try worked). Report lines only.
static void o0_annotate(const char *file, char *out, size_t n) {
    const char *b = file;
    for (const char *p = file; *p; p++)
        if (*p == '\\' || *p == '/') b = p + 1;
    const char *dot = strrchr(b, '.');
    const char *lv = o0_level(b, dot ? (size_t)(dot - b) : strlen(b));
    size_t l = strlen(out);
    if (l + 1 >= n) return;
    if (!lv) snprintf(out + l, n - l, "  {%s}", b);
    else if (!strcmp(lv, "O0")) snprintf(out + l, n - l, "  {%s, -O0}", b);
    else snprintf(out + l, n - l, "  {%s, -%s, normally -O0}", b, lv);
}
static void where(HANDLE proc, uint64_t fn, char *out, size_t n) {
    if (fn < exe_lo || fn >= exe_hi) return;
    IMAGEHLP_LINE64 ln = {0};
    ln.SizeOfStruct = sizeof ln;
    DWORD disp = 0;
    if (SymGetLineFromAddr64(proc, fn, &disp, &ln) && ln.FileName) o0_annotate(ln.FileName, out, n);
}

// [UIT 0533] whether dbghelp has the game executable's own PDB. Without it dbghelp falls back to the executable's
// export table (libopus is linked with its exports), so every address took the name of the nearest export below it
// (build 19's "opus_custom_mode_destroy" 34%): then the game's own addresses are named from .pdata (exe+0x...) only.
static void sym_check(HANDLE proc) {
    IMAGEHLP_MODULE64 mi;
    memset(&mi, 0, sizeof mi);
    mi.SizeOfStruct = sizeof mi;
    DWORD64 base = (DWORD64)exe_lo;
    SymLoadModuleEx(proc, NULL, NULL, NULL, base, 0, NULL, 0);   // (no-op when SymInitialize enumerated it)
    if (!SymGetModuleInfo64(proc, base, &mi)) {
        exe_pdb = 0;
        snprintf(exe_sym_note, sizeof exe_sym_note, "no module information (error %lu)", (unsigned long)GetLastError());
        return;
    }
    exe_pdb = mi.SymType == SymPdb && !mi.PdbUnmatched && !mi.DbgUnmatched;
    const char *kind = mi.SymType == SymPdb ? "PDB" : mi.SymType == SymExport ? "exports only" : mi.SymType == SymNone ? "none"
                     : mi.SymType == SymDeferred ? "not loaded" : mi.SymType == SymCoff ? "COFF" : "other";
    if (exe_pdb) snprintf(exe_sym_note, sizeof exe_sym_note, "%s", mi.LoadedPdbName[0] ? mi.LoadedPdbName : mi.CVData);
    else snprintf(exe_sym_note, sizeof exe_sym_note, "symbols: %s%s; the executable names %s", kind,
                  mi.PdbUnmatched ? " (a PDB was found but does not match the executable)" : "", mi.CVData[0] ? mi.CVData : "no PDB");
}
static void sym_init(HANDLE proc) {
    static int done;
    if (done++) return;
    if (!exe_hi) module_range(GetModuleHandleA(NULL), &exe_lo, &exe_hi);
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);   // [UIT 0359] lines: the file
    // [UIT 0533] the PDB is looked for next to the executable and in its build folder too (where the build links it),
    // not only at the path the link wrote into it (another drive letter or a moved folder)
    char exe[MAX_PATH], path[3 * MAX_PATH + 8] = "";
    DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (n && n < MAX_PATH) {
        char *sl = strrchr(exe, '\\');
        if (sl) {
            *sl = 0;
            snprintf(path, sizeof path, "%s\\build;%s", exe, exe);   // the build folder first: a stale PDB beside the exe is never preferred
        }
    }
    SymInitialize(proc, path[0] ? path : NULL, TRUE);
    sym_check(proc);
    o0_load("build/o0-files.txt");
}
// For other development tools (watch.c): the function a host address belongs to, as in the profile report.
uint64_t runtime_symbolize(uint64_t rip, char *out, size_t n) {
    HANDLE proc = GetCurrentProcess();
    sym_init(proc);
    return describe(proc, rip, out, n);
}

static void named(HANDLE proc, uint64_t fn, char *out, size_t n) {   // [UIT 0359] describe() and the file
    describe(proc, fn, out, n);
    where(proc, fn, out, n);
}

// [UIT 0521] Hot source lines: the running samples of the 12 busiest functions outside the recompiled game code (the
// renderer, the runtime), by the PDB's line of each sampled address. A function's share says where it is slow only to
// the function; these say which line. [UIT 0522] Code inlined into the function counts at the line that calls it (dbghelp
// gives the outer function's line; build 15's report had no line of vkb_pool_tcache.h although ptc_find was inlined).
typedef struct { uint64_t fn; uint32_t count, line; char file[48]; } Line;
static int by_line(const void *a, const void *b) {
    const Line *x = a, *y = b;
    int c = strcmp(x->file, y->file);
    if (c) return c;
    if (x->line != y->line) return x->line < y->line ? -1 : 1;
    return x->fn < y->fn ? -1 : x->fn > y->fn ? 1 : 0;
}
static int by_line_count(const void *a, const void *b) {
    uint32_t x = ((const Line *)a)->count, y = ((const Line *)b)->count;
    return x < y ? 1 : x > y ? -1 : 0;
}
static void base_name(const char *path, char *out, size_t n) {
    const char *b = path;
    for (const char *q = path; *q; q++)
        if (*q == '\\' || *q == '/') b = q + 1;
    snprintf(out, n, "%s", b);
}
#define HOT_FNS 12
static void hot_lines(FILE *f, HANDLE proc, const Fn *e, unsigned nall, const Fn *raw, unsigned n, uint64_t busy, const char *px) {
    uint64_t pick[HOT_FNS];
    unsigned np = 0;
    for (unsigned i = 0; i < nall && np < HOT_FNS; i++) {   // e: by count
        if (e[i].fn & FLAGS || e[i].fn < exe_lo || e[i].fn >= exe_hi) continue;
        char name[160];
        describe(proc, e[i].fn, name, sizeof name);
        if (!strncmp(name, "f_", 2)) continue;
        pick[np++] = e[i].fn;
    }
    Line *L = calloc(n ? n : 1, sizeof *L);
    if (!L) return;
    unsigned nl = 0;
    for (unsigned i = 0; i < n; i++) {
        if (raw[i].fn & FLAGS) continue;
        unsigned j = 0;
        while (j < np && pick[j] != raw[i].fn) j++;
        if (j == np) continue;
        IMAGEHLP_LINE64 ln = {0};
        ln.SizeOfStruct = sizeof ln;
        DWORD disp = 0;
        Line l = {raw[i].fn, raw[i].count, 0, "?"};
        if (SymGetLineFromAddr64(proc, raw[i].rip, &disp, &ln) && ln.FileName) { base_name(ln.FileName, l.file, sizeof l.file); l.line = ln.LineNumber; }
        L[nl++] = l;
    }
    qsort(L, nl, sizeof *L, by_line);
    unsigned m = 0;
    for (unsigned i = 0; i < nl; i++) {
        if (m && L[m - 1].fn == L[i].fn && L[m - 1].line == L[i].line && !strcmp(L[m - 1].file, L[i].file)) L[m - 1].count += L[i].count;
        else L[m++] = L[i];
    }
    qsort(L, m, sizeof *L, by_line_count);
    fprintf(f, "\n== [UIT 0521] Hot source lines of the %u busiest functions outside the recompiled game code (share of all running samples; "
               "inlined code counts at the line of its call) ==\n", np);
    fprintf(stderr, "%s hot source lines (renderer, runtime):\n", px);
    for (unsigned i = 0; i < m && i < 60; i++) {
        char name[160];
        describe(proc, L[i].fn, name, sizeof name);
        fprintf(f, "%6.2f%%  %8u  %s:%u  (in %s)\n", 100.0 * L[i].count / (busy ? busy : 1), L[i].count, L[i].file, L[i].line, name);
        if (i < 25) fprintf(stderr, "%s %6.2f%%  %s:%u  (in %s)\n", px, 100.0 * L[i].count / (busy ? busy : 1), L[i].file, L[i].line, name);
    }
    free(L);
}
// [UIT 0521] Time in DLLs by DLL function and the game executable's call site (all threads): which call of which
// function is the driver's time, which a memcmp or memcpy. The call site is the line of the call (return address - 1).
typedef struct { uint64_t callee, site; uint32_t count; } Site;
static int by_site(const void *a, const void *b) {
    const Site *x = a, *y = b;
    if (x->callee != y->callee) return x->callee < y->callee ? -1 : 1;
    return x->site < y->site ? -1 : x->site > y->site ? 1 : 0;
}
static int by_site_count(const void *a, const void *b) {
    uint32_t x = ((const Site *)a)->count, y = ((const Site *)b)->count;
    return x < y ? 1 : x > y ? -1 : 0;
}
static void dll_sites(FILE *f, HANDLE proc, const Set *S, uint64_t busy, const char *px) {
    unsigned n = 0;
    for (unsigned i = 0; i < PAIRS; i++) n += S->pairs[i].count != 0;
    Site *P = calloc(n ? n : 1, sizeof *P);
    if (!P) return;
    unsigned k = 0;
    for (unsigned i = 0; i < PAIRS; i++) {
        const Pair *p = &S->pairs[i];
        if (!p->count) continue;
        char name[160];
        P[k++] = (Site){describe(proc, p->callee, name, sizeof name), p->site, p->count};   // a leaf's address: its function
    }
    qsort(P, k, sizeof *P, by_site);
    unsigned m = 0;
    for (unsigned i = 0; i < k; i++) {
        if (m && P[m - 1].callee == P[i].callee && P[m - 1].site == P[i].site) P[m - 1].count += P[i].count;
        else P[m++] = P[i];
    }
    qsort(P, m, sizeof *P, by_site_count);
    fprintf(f, "\n== [UIT 0521] Time in DLLs by DLL function and call site in the game executable (share of all running samples; "
               "a DLL function without symbols is named by its nearest export) ==\n");
    fprintf(stderr, "%s time in DLLs by function and call site:\n", px);
    for (unsigned i = 0; i < m && i < 40; i++) {
        char cn[160], sn[160], file[48] = "?";
        describe(proc, P[i].callee, cn, sizeof cn);
        describe(proc, P[i].site, sn, sizeof sn);
        IMAGEHLP_LINE64 ln = {0};
        ln.SizeOfStruct = sizeof ln;
        DWORD disp = 0;
        unsigned line = 0;
        if (SymGetLineFromAddr64(proc, P[i].site - 1, &disp, &ln) && ln.FileName) { base_name(ln.FileName, file, sizeof file); line = ln.LineNumber; }
        fprintf(f, "%6.2f%%  %8u  %s  <-  %s at %s:%u\n", 100.0 * P[i].count / (busy ? busy : 1), P[i].count, cn, sn, file, line);
        if (i < 15) fprintf(stderr, "%s %6.2f%%  %s  <-  %s at %s:%u\n", px, 100.0 * P[i].count / (busy ? busy : 1), cn, sn, file, line);
    }
    free(P);
}

static unsigned reports_written;   // [UIT 0444] reports of this run in the file (the final one included)
static void report(const Set *S, const char *path, double seconds, int bench) {
    HANDLE proc = GetCurrentProcess();
    sym_init(proc);
    CreateDirectoryA("diag", NULL);   // the default's folder (development output in the game folder)
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);   // [UIT 0363] replaced whole when complete
    FILE *f = fopen(tmp, "w");
    if (!f) { fprintf(stderr, "[prof] cannot write %s\n", tmp); return; }
    unsigned n = 0;
    for (unsigned i = 0; i < TABLE; i++) n += S->table[i].count != 0;
    Fn *e = calloc(n ? n : 1, sizeof *e), *t = calloc(n ? n : 1, sizeof *t);
    if (!e || !t) runtime_fail("profiler report memory");
    // one entry per (rip, thread): its function start; names only for the functions that make the report
    unsigned k = 0;
    for (unsigned i = 0; i < TABLE; i++) {
        Slot *s = &S->table[i];
        if (!s->count) continue;
        char name[160];
        e[k++] = (Fn){describe(proc, s->rip & ~FLAGS, name, sizeof name) | (s->rip & FLAGS), s->count, s->thread, NULL, s->rip & ~FLAGS};
    }
    memcpy(t, e, n * sizeof *e);
    Fn *raw = malloc((n ? n : 1) * sizeof *raw);   // [UIT 0521] per sampled address, for the hot lines
    if (!raw) runtime_fail("profiler report memory");
    memcpy(raw, e, n * sizeof *e);
    qsort(e, n, sizeof *e, by_fn);
    unsigned nall = fold(e, n, 0);
    qsort(e, nall, sizeof *e, by_count);
    qsort(t, n, sizeof *t, by_thread_fn);
    unsigned nthr = fold(t, n, 1);
    uint64_t busy = 0;
    for (unsigned i = 0; i < nthreads; i++) busy += S->thread_samples[i] - S->thread_wait[i];
    fprintf(f, "TOTK CPU profile: %.1f s, %llu samples (%llu running, %llu waiting in the kernel), %u threads, %llu lost\n",
            seconds, (unsigned long long)S->samples_total, (unsigned long long)busy,
            (unsigned long long)(S->samples_total - busy), nthreads, (unsigned long long)S->samples_lost);
    if (exe_pdb == 0)   // [UIT 0533]
        fprintf(f, "WARNING: the game's PDB was not loaded (%s): its own functions are named exe+0x... from the unwind table.\n", exe_sym_note);
    fprintf(f, "One sample per thread per ~1 ms: a thread busy all the time collects ~1000 samples a second.\n");
    if (bench) fprintf(f, "[UIT 0521] Only the samples taken while a Shift+F8 benchmark ran (from its start to its end).\n");
    fprintf(f, "\n");
    // [UIT 0147] where the running samples are: recompiled game code (f_...), the DLLs (GPU driver, C runtime) or the
    // rest of the executable (the runtime, the renderer)
    uint64_t in_game = 0, in_dll = 0, in_exe = 0;
    for (unsigned i = 0; i < nall; i++) {
        if (e[i].fn & FLAGS) continue;
        char name[160];
        describe(proc, e[i].fn, name, sizeof name);
        if (!strncmp(name, "f_", 2)) in_game += e[i].count;
        else if (e[i].fn >= exe_lo && e[i].fn < exe_hi) in_exe += e[i].count;
        else in_dll += e[i].count;
    }
    double all = (double)(in_game + in_dll + in_exe ? in_game + in_dll + in_exe : 1);
    fprintf(f, "Running samples: %.1f%% in recompiled game code (f_...), %.1f%% in the rest of the executable (runtime, "
               "renderer), %.1f%% in DLLs (GPU driver, C runtime, system).\n\n",
            100 * in_game / all, 100 * in_exe / all, 100 * in_dll / all);
    const char *px = bench ? "[prof] [benchmark window]" : "[prof]";   // [UIT 0521]
    fprintf(stderr, "%s after %.0f s: %llu samples; running: %.1f%% recompiled game code, %.1f%% runtime + renderer, "
                    "%.1f%% DLLs (driver, C runtime)\n", px, seconds, (unsigned long long)S->samples_total,
            100 * in_game / all, 100 * in_exe / all, 100 * in_dll / all);
    fprintf(stderr, "%s top functions, all threads (share of running samples):\n", px);
    fprintf(f, "== Running samples by function (all threads) ==\n");
    for (unsigned i = 0, shown = 0; i < nall && shown < 100; i++) {
        if (e[i].fn & FLAGS) continue;
        shown++;
        char name[240];
        named(proc, e[i].fn, name, sizeof name);
        fprintf(f, "%6.2f%%  %8u  %s\n", 100.0 * e[i].count / (busy ? busy : 1), e[i].count, name);
        if (shown <= 25) fprintf(stderr, "%s %6.2f%%  %s\n", px, 100.0 * e[i].count / (busy ? busy : 1), name);
    }
    hot_lines(f, proc, e, nall, raw, n, busy, px);   // [UIT 0521]
    dll_sites(f, proc, S, busy, px);
    // [UIT 0363] the game's main thread: the game-code thread with the most samples in recompiled game code (f_...),
    // picked once and kept while it lives (a busier submit thread no longer takes its place between reports)
    unsigned main_th = MAX_THREADS;
    for (unsigned th = 0; th < nthreads && main_tid; th++)
        if (tids[th] == main_tid && S->thread_samples[th] > S->thread_wait[th]) main_th = th;
    if (main_th == MAX_THREADS) {
        uint64_t game_samples[MAX_THREADS] = {0};
        for (unsigned i = 0; i < nthr; i++) {
            if (t[i].fn & FLAGS || t[i].thread >= MAX_THREADS || !is_guest(tids[t[i].thread])) continue;
            char name[160];
            describe(proc, t[i].fn, name, sizeof name);
            if (!strncmp(name, "f_", 2)) game_samples[t[i].thread] += t[i].count;
        }
        for (unsigned th = 0; th < nthreads; th++)
            if (game_samples[th] && (main_th == MAX_THREADS || game_samples[th] > game_samples[main_th])) main_th = th;
        if (main_th != MAX_THREADS) main_tid = tids[main_th];
    }
    if (main_th != MAX_THREADS)
        fprintf(f, "The game's main thread: %lu, the game-code thread with the most samples in recompiled game code; picked "
                   "once and kept in later reports.\n", tids[main_th]);
    fprintf(f, "\n== Threads (busy = share of the thread's samples outside kernel waits) ==\n");
    for (unsigned th = 0; th < nthreads; th++) {
        uint64_t run = S->thread_samples[th] - S->thread_wait[th];
        if (run < 50) continue;
        char label[96];
        thread_label(tids[th], label, sizeof label);
        fprintf(f, "thread %5lu%s%s%s%s: busy %5.1f%% (%llu running samples)\n", tids[th], is_guest(tids[th]) ? " [game code]" : "",
                th == main_th ? " [the game's main thread]" : "", *label ? " " : "", label, 100.0 * run / S->thread_samples[th],
                (unsigned long long)run);
        if (th == main_th)
            fprintf(stderr, "%s the game's main thread (%lu): busy %.1f%%; its top functions:\n", px, tids[th],
                    100.0 * run / S->thread_samples[th]);
        unsigned a = 0;
        while (a < nthr && t[a].thread != th) a++;
        unsigned b = a;
        while (b < nthr && t[b].thread == th) b++;
        qsort(t + a, b - a, sizeof *t, by_count);
        for (unsigned i = a, shown = 0; i < b && shown < 24; i++) {
            if (t[i].fn & FLAGS) continue;
            shown++;
            char name[240];
            named(proc, t[i].fn, name, sizeof name);
            fprintf(f, "        %5.1f%%  %s\n", 100.0 * t[i].count / run, name);
            if (th == main_th && shown <= 15) fprintf(stderr, "%s   %5.1f%%  %s\n", px, 100.0 * t[i].count / run, name);
        }
        fprintf(f, "      time in DLLs, by the game executable's function that called them:\n");
        for (unsigned i = a, shown = 0; i < b && shown < 16; i++) {
            if ((t[i].fn & FLAGS) != VIA) continue;
            shown++;
            char name[240];
            named(proc, t[i].fn & ~FLAGS, name, sizeof name);
            fprintf(f, "        %5.1f%%  %s\n", 100.0 * t[i].count / run, name);
        }
        for (int w = 0; w < 2; w++) {
            fprintf(f, "      waits (share of all its samples), by the %s game executable's function on the stack:\n", w ? "fourth" : "first");
            for (unsigned i = a, shown = 0; i < b && shown < 12; i++) {
                if ((t[i].fn & FLAGS) != (w ? FLAGS : (VIA | WAIT))) continue;
                shown++;
                char name[240];
                named(proc, t[i].fn & ~FLAGS, name, sizeof name);
                fprintf(f, "        %5.1f%%  %s\n", 100.0 * t[i].count / S->thread_samples[th], name);
            }
        }
    }
    int ok = !ferror(f);
    ok &= fclose(f) == 0;
    free(e);
    free(t);
    free(raw);
    if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        fprintf(stderr, "[prof] cannot write %s\n", path);
        return;
    }
    char full[MAX_PATH];
    if (!GetFullPathNameA(path, sizeof full, full, NULL)) snprintf(full, sizeof full, "%s", path);
    fprintf(stderr, "[prof] full report written to %s\n", full);
    fflush(stderr);
    if (!bench) reports_written++;   // [UIT 0444] (the session's reports; [UIT 0521] not the benchmark windows)
}

static double start_s, duration_s;
static char out_path[512] = "diag/profile.txt";

// [UIT 0521] The Shift+F8 benchmark's window: from the pass that sees it running to the pass that sees it ended, the
// samples also go to a set of their own, written as <report>-bench<N>.txt when it ends (N: 1, 2, ... in this run)
// with its top lists in the log ("[prof] [benchmark window]"). The session's report still has every sample.
static unsigned bench_n;
static uint64_t bench_t0;
static void bench_path(unsigned k, char *out, size_t n) {
    const char *dot = strrchr(out_path, '.'), *sl = strrchr(out_path, '\\'), *fs = strrchr(out_path, '/');
    if (fs > sl) sl = fs;
    size_t stem = dot && dot > (sl ? sl : out_path) ? (size_t)(dot - out_path) : strlen(out_path);
    snprintf(out, n, "%.*s-bench%u%s", (int)stem, out_path, k, out_path + stem);
}
// [UIT 0560] <report>-trace<N>.bin: "UITTRC1\0", u32 records, frames, depth, lost; the frames' times (us); the records.
// .txt: "T <index> <tid> <guest> <label>" a thread, "P <address> <function start> <name>" a sampled address.
static int by_u64(const void *a, const void *b) { uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b; return x < y ? -1 : x > y; }
static void trace_write(unsigned k) {
    if (!g_tr_live) return;
    InterlockedExchange(&g_tr_live, 0);
    uint32_t nf = g_tr_nf < TR_FRAMES ? (uint32_t)g_tr_nf : TR_FRAMES, h[4] = {g_tr_n, nf, TR_DEPTH, g_tr_lost};
    char path[640];
    CreateDirectoryA("diag", NULL);
    snprintf(path, sizeof path, "diag/profile-trace%u.bin", k);
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "[prof] cannot write %s\n", path); return; }
    fwrite("UITTRC1", 1, 8, f); fwrite(h, 4, 4, f); fwrite(g_tr_frame, 4, nf, f); fwrite(g_tr, sizeof *g_tr, g_tr_n, f);
    fclose(f);
    size_t n = 0, m = 0;
    uint64_t *u = malloc(((size_t)g_tr_n * TR_DEPTH + 1) * sizeof *u);
    if (!u) return;
    for (unsigned i = 0; i < g_tr_n; i++) for (int d = 0; d < g_tr[i].depth; d++) u[n++] = g_tr[i].pc[d];
    qsort(u, n, sizeof *u, by_u64);
    for (size_t i = 0; i < n; i++) if (!m || u[m - 1] != u[i]) u[m++] = u[i];
    snprintf(path, sizeof path, "diag/profile-trace%u.txt", k);
    f = fopen(path, "w");
    if (!f) { free(u); return; }
    HANDLE proc = GetCurrentProcess();
    sym_init(proc);
    for (unsigned t = 0; t < nthreads; t++) {
        char label[96];
        thread_label(tids[t], label, sizeof label);
        fprintf(f, "T %u %lu %d %s\n", t, tids[t], is_guest(tids[t]), label);
    }
    for (size_t i = 0; i < m; i++) {
        char name[240];
        uint64_t fn = describe(proc, u[i], name, sizeof name);
        fprintf(f, "P %llx %llx %s\n", (unsigned long long)u[i], (unsigned long long)fn, name);
    }
    fclose(f);
    free(u);
    fprintf(stderr, "[prof] [UIT 0560] trace of the benchmark: %u samples (%u lost, %u chains cut short), %u frames, %zu addresses: diag/profile-trace%u.bin\n",
            g_tr_n, g_tr_lost, g_tr_faults, nf, m, k);
}
static void bench_report(uint64_t now, int cut) {
    g_bench_on = 0;
    trace_write(bench_n + 1);   // [UIT 0560]
    char path[600];
    bench_path(++bench_n, path, sizeof path);
    double sec = (now - bench_t0) / 1e9;
    fprintf(stderr, "[prof] [benchmark window] %u: %.1f s sampled%s; report %s\n", bench_n, sec,
            cut ? " (the game closed during the benchmark: up to then)" : "", path);
    report(&g_bench, path, sec, 1);
}
static void bench_track(uint64_t now) {
    int b = uit_bench_running();
    if (b && !g_bench_on) {
        memset(g_bench.table, 0, TABLE * sizeof *g_bench.table);
        memset(g_bench.pairs, 0, PAIRS * sizeof *g_bench.pairs);
        g_bench.samples_total = g_bench.samples_lost = 0;
        memset(g_bench.thread_samples, 0, sizeof g_bench.thread_samples);
        memset(g_bench.thread_wait, 0, sizeof g_bench.thread_wait);
        bench_t0 = now;
        g_bench_on = 1;
        if (g_tr) { g_tr_n = g_tr_lost = 0; g_tr_nf = 0; g_tr_t0 = now; InterlockedExchange(&g_tr_live, 1); }   // [UIT 0560]
        fprintf(stderr, "[prof] [benchmark window] %u: sampling the benchmark on its own too\n", bench_n + 1);
    } else if (!b && g_bench_on) bench_report(now, 0);
}

static DWORD WINAPI profiler(void *unused) {
    (void)unused;
    timeBeginPeriod(1);
    if (WaitForSingleObject(stop_ev, (DWORD)(start_s * 1000)) == WAIT_OBJECT_0) {   // [UIT 0363] closed before the start
        fprintf(stderr, "[prof] the game closed before sampling started: no report\n");
        SetEvent(done_ev);
        return 0;
    }
    // [UIT 0444] the symbols (the PDB, ~1 GB for the game) are loaded now, before sampling, not in the first report: a
    // run closed before its first 5-minute report paid for that load in the final report, which then took over the
    // exit's wait (b8 control run, 299 s) and was dropped
    uint64_t s0 = runtime_now_ns();
    sym_init(GetCurrentProcess());
    char probe[160];
    describe(GetCurrentProcess(), exe_lo + 0x1000, probe, sizeof probe);   // (makes the deferred load happen)
    fprintf(stderr, "[prof] symbols loaded in %.1f s\n", (runtime_now_ns() - s0) / 1e9);
    if (exe_pdb == 1) fprintf(stderr, "[prof] [UIT 0533] symbols: %s\n", exe_sym_note);
    else fprintf(stderr, "[prof] [UIT 0533] WARNING: the game's PDB was not loaded (%s): the report names the game's own "
                 "functions exe+0x... only. Build the game again (tools/setup.py) so build\\UltraInstinctTears.pdb matches "
                 "UltraInstinctTears.exe\n", exe_sym_note);
    fprintf(stderr, "[prof] sampling for %.0f s\n", duration_s);
    DWORD self = GetCurrentThreadId();
    uint64_t t0 = runtime_now_ns(), end = t0 + (uint64_t)(duration_s * 1e9);
    uint64_t listed = 0, passes = 0, reports = 0;
    int closing = 0;
    for (uint64_t now; (now = runtime_now_ns()) < end; passes++) {
        if (now - listed >= 500000000ull) { list_threads(self); listed = now; }
        bench_track(now);   // [UIT 0521]
        sample_all();
        if (period_s > 0 && now - t0 >= (uint64_t)((reports + 1) * period_s * 1e9)) {   // [UIT 0147]
            reports++;
            report(&g_all, out_path, (now - t0) / 1e9, 0);
        }
        if (WaitForSingleObject(stop_ev, 1) == WAIT_OBJECT_0) { closing = 1; break; }   // [UIT 0363] the 1 ms pause, ended early by closing
    }
    double sampled = (runtime_now_ns() - t0) / 1e9;
    fprintf(stderr, "[prof] %s after %.0f s: %.0f passes a second; writing the final report\n",
            closing ? "game closing" : "sampling done", sampled, passes / (sampled > 0 ? sampled : 1));
    uint64_t closed_at = runtime_now_ns();
    report(&g_all, out_path, sampled, 0);
    if (g_bench_on) bench_report(closed_at, 1);   // [UIT 0521] a benchmark still running: its window so far (after the session's)
    SetEvent(done_ev);
    return 0;
}

void runtime_profiler_start(void) {
    const char *e = getenv("TOTK_PROF");
    const char *g = getenv("TOTK_PROF_GAME");
    char path[512] = "";
    if ((!e || !*e) && g && *g && strcmp(g, "0")) {   // [UIT 0147] the launcher's switch: whole session, reports every 5 min
        start_s = 30;
        duration_s = 1e7;
        period_s = 300;
    } else if (!e || !*e) return;
    else if (sscanf(e, "%lf:%lf:%511s", &start_s, &duration_s, path) < 2 || start_s < 0 || duration_s <= 0) {
        fprintf(stderr, "[prof] TOTK_PROF=%s: want <start s>:<seconds>[:<report path>]\n", e);
        return;
    }
    if (*path) snprintf(out_path, sizeof out_path, "%s", path);
    // [UIT 0444] an earlier run's report is moved aside (<name>-previous.txt): the file is then this run's or missing,
    // never an older run's that looks fresh (a final report that was not finished in time left the previous one)
    if (GetFileAttributesA(out_path) != INVALID_FILE_ATTRIBUTES) {
        char prev[600];
        const char *dot = strrchr(out_path, '.'), *sl = strrchr(out_path, '\\'), *fs = strrchr(out_path, '/');
        if (fs > sl) sl = fs;
        size_t stem = dot && dot > (sl ? sl : out_path) ? (size_t)(dot - out_path) : strlen(out_path);
        snprintf(prev, sizeof prev, "%.*s-previous%s", (int)stem, out_path, out_path + stem);
        if (MoveFileExA(out_path, prev, MOVEFILE_REPLACE_EXISTING))
            fprintf(stderr, "[prof] the previous run's report is now %s\n", prev);
        else if (DeleteFileA(out_path)) fprintf(stderr, "[prof] the previous run's report was removed\n");
        else fprintf(stderr, "[prof] note: %s is from an earlier run and could not be moved aside\n", out_path);
    }
    g_all.table = calloc(TABLE, sizeof *g_all.table);
    g_bench.table = calloc(TABLE, sizeof *g_bench.table);   // [UIT 0521]
    g_all.pairs = calloc(PAIRS, sizeof *g_all.pairs);
    g_bench.pairs = calloc(PAIRS, sizeof *g_bench.pairs);
    const char *tr = getenv("TOTK_PROF_TRACE");   // [UIT 0560]
    if (tr && *tr == '1') {
        g_tr = malloc(TR_RECS * sizeof *g_tr);
        g_tr_frame = malloc(TR_FRAMES * sizeof *g_tr_frame);
        if (!g_tr || !g_tr_frame) { free(g_tr); g_tr = NULL; }
        else AddVectoredExceptionHandler(1, trace_fault);
        fprintf(stderr, "[prof] [UIT 0560] each benchmark's samples are also written with their times (TOTK_PROF_TRACE)%s\n", g_tr ? "" : ": no memory, off");
    }
    if (!g_all.table || !g_bench.table || !g_all.pairs || !g_bench.pairs) runtime_fail("profiler table");
    for (unsigned k = 1; k <= 32; k++) {   // [UIT 0521] an earlier run's benchmark reports never look like this run's
        char bp[600];
        bench_path(k, bp, sizeof bp);
        if (GetFileAttributesA(bp) != INVALID_FILE_ATTRIBUTES && DeleteFileA(bp) && k == 1)
            fprintf(stderr, "[prof] the previous run's benchmark reports were removed\n");
    }
    ntdll = GetModuleHandleA("ntdll.dll");
    win32u = GetModuleHandleA("win32u.dll");
    module_range(ntdll, &ntdll_lo, &ntdll_hi);
    module_range(win32u, &win32u_lo, &win32u_hi);
    module_range(GetModuleHandleA(NULL), &exe_lo, &exe_hi);
    stop_ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    done_ev = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!stop_ev || !done_ev) { fprintf(stderr, "[prof] cannot create its events: off\n"); return; }
    armed = 1;
    HANDLE h = CreateThread(NULL, 0, profiler, NULL, 0, NULL);
    if (h) SetThreadPriority(h, THREAD_PRIORITY_HIGHEST);
    else { armed = 0; fprintf(stderr, "[prof] cannot start its thread: off\n"); return; }
    if (period_s > 0)
        fprintf(stderr, "[prof] armed (TOTK_PROF_GAME): sampling from %.0f s after launch until the game closes; a report every "
                        "%.0f s to %s and a top list here\n", start_s, period_s, out_path);
    else fprintf(stderr, "[prof] armed: %.0f s from now, for %.0f s, report %s\n", start_s, duration_s, out_path);
}

// [UIT 0363] The game is closing (window_sdl.c window_exit): sampling stops and the final report starts being written
// while the rest of the exit runs. No-op when the profiler is off.
void runtime_profiler_stop(void) {
    if (armed && stop_ev) SetEvent(stop_ev);
}
// [UIT 0363] Wait at most max_ms for the final report (the exit's own watchdog still ends the process if this hangs)
void runtime_profiler_finish(unsigned max_ms) {
    if (!armed || !done_ev) return;
    SetEvent(stop_ev);
    if (WaitForSingleObject(done_ev, max_ms) == WAIT_OBJECT_0) return;
    if (reports_written)   // [UIT 0444] says what the file holds now
        fprintf(stderr, "[prof] the final report took over %u ms: %s is this run's last 5-minute report (%u written), "
                        "without the minutes after it\n", max_ms, out_path, reports_written);
    else fprintf(stderr, "[prof] the final report took over %u ms: no report of this run (%s is not there)\n", max_ms, out_path);
}
