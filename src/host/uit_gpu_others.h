// [UIT 0561] The other programs that used the graphics card during a benchmark (in its .txt and the log): a recorder, an
// overlay or an animated wallpaper takes GPU time from the game, often at a rate of its own, and nothing in the game's
// own numbers shows it. Windows counts the time each program had on each GPU engine ("GPU Engine" performance counters,
// readable without administrator rights): read when the run starts and when it ends, off the game's threads.
// TOTK_BENCH_GPU_OTHERS=0: not read.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// "pid_1234_luid_0x..._phys_0_eng_3_engtype_VideoEncode": the program and the engine's kind
static inline int go_parse(const char *inst, unsigned *pid, char *eng, size_t n) {
    if (sscanf(inst, "pid_%u_", pid) != 1) return 0;
    const char *t = strstr(inst, "engtype_");
    snprintf(eng, n, "%s", t && t[8] ? t + 8 : "other");
    return 1;
}
typedef struct { unsigned pid; char eng[24]; uint64_t t; } go_use;   // t: 100 ns
static inline void go_add(go_use *u, int *n, int cap, unsigned pid, const char *eng, uint64_t t) {
    for (int i = 0; i < *n; i++) if (u[i].pid == pid && !strcmp(u[i].eng, eng)) { u[i].t += t; return; }
    if (*n == cap) return;
    u[*n].pid = pid; u[*n].t = t;
    snprintf(u[(*n)++].eng, sizeof u[0].eng, "%s", eng);
}
// [UIT 0567] the desktop compositor takes a share of the 3D engine worth telling the player about
static inline int go_desktop_heavy(const char *name, const char *eng, double percent) {
    return percent >= 8 && !strcmp(eng, "3D") && !strcmp(name, "dwm.exe");
}
static inline int go_cmp(const void *a, const void *b) {
    uint64_t x = ((const go_use *)a)->t, y = ((const go_use *)b)->t;
    return x < y ? 1 : x > y ? -1 : 0;
}
// now less before, per program and engine, largest first; a counter that went back (the program restarted) counts whole
static inline int go_diff(const go_use *a, int na, go_use *b, int nb) {
    int m = 0;
    for (int i = 0; i < nb; i++) {
        uint64_t was = 0;
        for (int k = 0; k < na; k++) if (a[k].pid == b[i].pid && !strcmp(a[k].eng, b[i].eng)) was = a[k].t;
        go_use u = b[i];
        if (u.t >= was) u.t -= was;
        if (u.t) b[m++] = u;
    }
    qsort(b, (size_t)m, sizeof *b, go_cmp);
    return m;
}

#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
// (pdh.h is not in every toolchain this is built with: what is used of it, all taken from pdh.dll at run time)
typedef LONG PDH_STATUS;
typedef HANDLE PDH_HQUERY, PDH_HCOUNTER;
typedef struct { DWORD CStatus; FILETIME TimeStamp; LONGLONG FirstValue, SecondValue; DWORD MultiCount; } go_raw;
typedef struct { LPWSTR szName; go_raw RawValue; } go_raw_item;
enum { GO_MAX = 1024 };
typedef struct { int n; uint64_t at; go_use u[GO_MAX]; } go_snap;
static inline int go_read(go_snap *s) {   // 0: no such counters
    static PDH_STATUS(WINAPI *open)(LPCWSTR, DWORD_PTR, PDH_HQUERY *), (WINAPI *add)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *),
        (WINAPI *collect)(PDH_HQUERY), (WINAPI *arr)(PDH_HCOUNTER, LPDWORD, LPDWORD, go_raw_item *), (WINAPI *shut)(PDH_HQUERY);
    HMODULE m = LoadLibraryExA("pdh.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    s->n = 0; s->at = GetTickCount64();
    if (!m) return 0;
    *(FARPROC *)&open = GetProcAddress(m, "PdhOpenQueryW"); *(FARPROC *)&add = GetProcAddress(m, "PdhAddEnglishCounterW");
    *(FARPROC *)&collect = GetProcAddress(m, "PdhCollectQueryData"); *(FARPROC *)&arr = GetProcAddress(m, "PdhGetRawCounterArrayW");
    *(FARPROC *)&shut = GetProcAddress(m, "PdhCloseQuery");
    if (!open || !add || !collect || !arr || !shut) return 0;
    PDH_HQUERY q; PDH_HCOUNTER c;
    if (open(NULL, 0, &q)) return 0;
    int ok = 0;
    if (!add(q, L"\\GPU Engine(*)\\Running Time", 0, &c) && !collect(q)) {
        s->at = GetTickCount64();
        DWORD bytes = 0, cnt = 0;
        arr(c, &bytes, &cnt, NULL);
        go_raw_item *it = bytes ? (go_raw_item *)malloc(bytes) : NULL;
        if (it && !arr(c, &bytes, &cnt, it)) {
            ok = 1;
            for (DWORD i = 0; i < cnt; i++) {
                char inst[256], eng[24];
                unsigned pid;
                if (!WideCharToMultiByte(CP_UTF8, 0, it[i].szName, -1, inst, sizeof inst, NULL, NULL)) continue;
                if (go_parse(inst, &pid, eng, sizeof eng)) go_add(s->u, &s->n, GO_MAX, pid, eng, (uint64_t)it[i].RawValue.FirstValue);
            }
        }
        free(it);
    }
    shut(q);
    return ok;
}
static inline void go_name(unsigned pid, char *out, size_t n) {
    snprintf(out, n, "process %u", pid);
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W e; e.dwSize = sizeof e;
    for (BOOL ok = Process32FirstW(h, &e); ok; ok = Process32NextW(h, &e))
        if (e.th32ProcessID == pid) { WideCharToMultiByte(CP_UTF8, 0, e.szExeFile, -1, out, (int)n, NULL, NULL); break; }
    CloseHandle(h);
}
static go_snap *go_first;
int nv_present_value(void);   // nv_profile.c
static HANDLE go_thread;
static DWORD WINAPI go_start_(void *p) { if (!go_read((go_snap *)p)) ((go_snap *)p)->n = -1; return 0; }
static inline void go_start(void) {
    const char *e = getenv("TOTK_BENCH_GPU_OTHERS");
    if (e && *e == '0') return;
    if (!go_first && !(go_first = (go_snap *)malloc(sizeof *go_first))) return;
    if (go_thread) { WaitForSingleObject(go_thread, 5000); CloseHandle(go_thread); }
    go_thread = CreateThread(NULL, 0, go_start_, go_first, 0, NULL);
}
static inline void go_finish(char *out, size_t cap) {   // the report's section ("" when not read)
    *out = 0;
    if (!go_thread) return;
    DWORD w = WaitForSingleObject(go_thread, 5000);
    if (w != WAIT_OBJECT_0) return;
    CloseHandle(go_thread); go_thread = NULL;
    go_snap *b = (go_snap *)malloc(sizeof *b);
    if (!b) return;
    size_t o = (size_t)snprintf(out, cap, "\nGraphics card time by program (share of the run on each of the card's engines)\n");
    if (go_first->n < 0 || !go_read(b)) snprintf(out + o, cap - o, "  not available from Windows\n");
    else {
        double dt = (double)(b->at - go_first->at) * 1e4;
        int heavy = 0;
        int n = go_diff(go_first->u, go_first->n, b->u, b->n);
        for (int i = 0; i < n && i < 20 && o + 200 < cap; i++) {
            double pc = dt > 0 ? 100.0 * (double)b->u[i].t / dt : 0;
            if (pc < 0.05) break;
            char nm[120];
            go_name(b->u[i].pid, nm, sizeof nm);
            o += (size_t)snprintf(out + o, cap - o, "  %6.2f%%  %-14s %s%s\n", pc, b->u[i].eng, nm, b->u[i].pid == GetCurrentProcessId() ? " (the game)" : "");
            if (go_desktop_heavy(nm, b->u[i].eng, pc)) heavy = 1;
        }
        if (heavy && nv_present_value() >= -1 && nv_present_value() != 1 && o + 300 < cap)   // [UIT 0567] an NVIDIA driver, not layered yet
            snprintf(out + o, cap - o, "  dwm.exe is the Windows desktop drawing the game's frames again. In fullscreen, try the launcher: Graphics > More display settings > Skip the Windows desktop (NVIDIA).\n");
    }
    free(b);
}
#else
static inline void go_start(void) {}
static inline void go_finish(char *out, size_t cap) { if (cap) *out = 0; }
#endif
