// [UIT 0573] Linux: the few Windows calls the renderer uses (src/gfx), done with their Linux equivalents. Only on the include
// path of a Linux build; Windows uses its own <windows.h>. Not a general replacement: a call that is not here does not compile.
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

typedef void *HANDLE, *HMODULE, *PVOID;
typedef uint32_t DWORD;   // (32 bits as on Windows; %lu lines print it widened by the caller)
typedef unsigned long ULONG;
typedef int BOOL;
typedef unsigned char *PUCHAR;
typedef size_t SIZE_T;
typedef uintptr_t ULONG_PTR;
typedef unsigned long long ULONG64;
#define WINAPI
#define TRUE 1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

// ---- threads. A thread handle is its CPU clock (or this thread, -2).
static inline DWORD GetCurrentThreadId(void) { static __thread DWORD t; return t ? t : (t = (DWORD)syscall(SYS_gettid)); }
static inline HANDLE GetCurrentThread(void) { return (HANDLE)(intptr_t)-2; }
static inline HANDLE GetCurrentProcess(void) { return (HANDLE)(intptr_t)-1; }
#define GetLastError() ((unsigned long)errno)
#define THREAD_QUERY_LIMITED_INFORMATION 0
static inline BOOL DuplicateHandle(HANDLE p, HANDLE h, HANDLE q, HANDLE *out, DWORD a, BOOL b, DWORD c) {   // (GetCurrentThread only)
    (void)p; (void)h; (void)q; (void)a; (void)b; (void)c;
    clockid_t clk;
    if (pthread_getcpuclockid(pthread_self(), &clk)) return 0;
    *out = (HANDLE)(uintptr_t)(1ull << 40 | (uint32_t)clk);
    return 1;
}
typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
static inline void uit_filetime(FILETIME *f, uint64_t ns) { ns /= 100; f->dwLowDateTime = (DWORD)ns; f->dwHighDateTime = (DWORD)(ns >> 32); }
static inline BOOL uit_cpu_times(clockid_t clk, FILETIME *c, FILETIME *x, FILETIME *k, FILETIME *u) {   // all of it as user time
    struct timespec t;
    if (clock_gettime(clk, &t)) return 0;
    uit_filetime(c, 0); uit_filetime(x, 0); uit_filetime(k, 0);
    uit_filetime(u, (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec);
    return 1;
}
static inline BOOL GetThreadTimes(HANDLE h, FILETIME *c, FILETIME *x, FILETIME *k, FILETIME *u) {
    return uit_cpu_times((uintptr_t)h >> 40 == 1 ? (clockid_t)(uint32_t)(uintptr_t)h : CLOCK_THREAD_CPUTIME_ID, c, x, k, u);
}
static inline BOOL GetProcessTimes(HANDLE h, FILETIME *c, FILETIME *x, FILETIME *k, FILETIME *u) { (void)h; return uit_cpu_times(CLOCK_PROCESS_CPUTIME_ID, c, x, k, u); }
static inline BOOL QueryThreadCycleTime(HANDLE h, ULONG64 *c) { (void)h; (void)c; return 0; }   // not known (diagnostics only)
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
#define THREAD_PRIORITY_LOWEST (-2)
#define THREAD_PRIORITY_NORMAL 0
static inline BOOL SetThreadPriority(HANDLE h, int p) {   // this thread only; raising it back needs rights a player's account may not have
    (void)h;
    return !setpriority(PRIO_PROCESS, (id_t)GetCurrentThreadId(), p <= -2 ? 10 : p == -1 ? 5 : 0);
}
static inline ULONG64 GetTickCount64(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (ULONG64)t.tv_sec * 1000 + (ULONG64)t.tv_nsec / 1000000; }
static inline void Sleep(DWORD ms) { struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000}; nanosleep(&t, NULL); }
typedef struct { DWORD dwNumberOfProcessors; } SYSTEM_INFO;
static inline void GetSystemInfo(SYSTEM_INFO *s) { long n = sysconf(_SC_NPROCESSORS_ONLN); s->dwNumberOfProcessors = n > 0 ? (DWORD)n : 1; }

// ---- reader-writer lock in one pointer, zero = unlocked, like SRWLOCK: the number of readers, or W (a writer has it).
// SLP: somebody sleeps on it, so the release wakes them all.
typedef struct { void *Ptr; } SRWLOCK, *PSRWLOCK;
#define SRWLOCK_INIT {0}
#define UIT_RW_W 0x40000000u
#define UIT_RW_SLP 0x80000000u
static inline _Atomic uint32_t *uit_rw(PSRWLOCK l) { return (_Atomic uint32_t *)(void *)l; }
static inline BOOL TryAcquireSRWLockShared(PSRWLOCK l) {
    uint32_t v = atomic_load_explicit(uit_rw(l), memory_order_relaxed);
    while (!(v & UIT_RW_W))
        if (atomic_compare_exchange_weak_explicit(uit_rw(l), &v, v + 1, memory_order_acquire, memory_order_relaxed)) return 1;
    return 0;
}
static inline BOOL TryAcquireSRWLockExclusive(PSRWLOCK l) {
    uint32_t v = atomic_load_explicit(uit_rw(l), memory_order_relaxed);
    while (!(v & ~UIT_RW_SLP))
        if (atomic_compare_exchange_weak_explicit(uit_rw(l), &v, v | UIT_RW_W, memory_order_acquire, memory_order_relaxed)) return 1;
    return 0;
}
static inline void uit_rw_wait(PSRWLOCK l, uint32_t busy) {   // sleep while any of the busy bits is set
    for (int i = 0; i < 100; i++) {
        if (!(atomic_load_explicit(uit_rw(l), memory_order_relaxed) & busy)) return;
        __builtin_ia32_pause();
    }
    uint32_t v = atomic_load_explicit(uit_rw(l), memory_order_relaxed);
    if (!(v & busy)) return;
    if (!(v & UIT_RW_SLP)) { if (!atomic_compare_exchange_strong(uit_rw(l), &v, v | UIT_RW_SLP)) return; v |= UIT_RW_SLP; }
    syscall(SYS_futex, l, FUTEX_WAIT_PRIVATE, v, NULL, NULL, 0);
}
static inline void AcquireSRWLockShared(PSRWLOCK l) { while (!TryAcquireSRWLockShared(l)) uit_rw_wait(l, UIT_RW_W); }
static inline void AcquireSRWLockExclusive(PSRWLOCK l) { while (!TryAcquireSRWLockExclusive(l)) uit_rw_wait(l, ~UIT_RW_SLP); }
static inline void uit_rw_wake(PSRWLOCK l) {
    atomic_fetch_and(uit_rw(l), ~UIT_RW_SLP);
    syscall(SYS_futex, l, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0);
}
static inline void ReleaseSRWLockShared(PSRWLOCK l) {   // (a sleeping writer waits for a change of the count: every release wakes)
    if (atomic_fetch_sub_explicit(uit_rw(l), 1, memory_order_release) & UIT_RW_SLP) uit_rw_wake(l);
}
static inline void ReleaseSRWLockExclusive(PSRWLOCK l) {
    if (atomic_fetch_and_explicit(uit_rw(l), ~UIT_RW_W, memory_order_release) & UIT_RW_SLP) uit_rw_wake(l);
}

// ---- memory. The addresses stay below 2^39 like everything the game sees (Linux would give 0x7f... ones).
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define MEM_RELEASE 0x8000
#define MEM_FREE 0x10000
#define PAGE_NOACCESS 1
#define PAGE_READONLY 2
#define PAGE_READWRITE 4
typedef struct { void *BaseAddress; SIZE_T RegionSize; unsigned long State, Protect; } MEMORY_BASIC_INFORMATION;
void *uit_low_alloc(size_t n, int access);                         // posix.c
int uit_low_free(void *p);
int uit_low_query(const void *p, MEMORY_BASIC_INFORMATION *mi);
static inline void *VirtualAlloc(void *at, SIZE_T n, DWORD type, DWORD prot) { (void)type; return at ? NULL : uit_low_alloc(n, prot != PAGE_NOACCESS); }
static inline BOOL VirtualFree(void *p, SIZE_T n, DWORD type) { (void)n; (void)type; return uit_low_free(p); }
static inline SIZE_T VirtualQuery(const void *p, MEMORY_BASIC_INFORMATION *mi, SIZE_T n) { (void)n; return uit_low_query(p, mi) ? sizeof *mi : 0; }
typedef struct { PVOID VirtualAddress; SIZE_T NumberOfBytes; } WIN32_MEMORY_RANGE_ENTRY, *PWIN32_MEMORY_RANGE_ENTRY;
typedef struct { DWORD dwLength, dwMemoryLoad; uint64_t ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile; } MEMORYSTATUSEX;
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX *m);                       // posix.c

// ---- files
#define INVALID_FILE_ATTRIBUTES 0xffffffffu
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_NORMAL 0x80
#define MOVEFILE_REPLACE_EXISTING 1
#define MOVEFILE_WRITE_THROUGH 8
static inline DWORD GetFileAttributesA(const char *p) { struct stat s; return stat(p, &s) ? INVALID_FILE_ATTRIBUTES : S_ISDIR(s.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL; }
static inline BOOL MoveFileExA(const char *a, const char *b, DWORD f) { return (f & MOVEFILE_REPLACE_EXISTING || access(b, F_OK)) && !rename(a, b); }
static inline BOOL CreateDirectoryA(const char *p, void *sa) { (void)sa; return !mkdir(p, 0755); }
static inline BOOL DeleteFileA(const char *p) { return !unlink(p); }
#define GENERIC_WRITE 0x40000000
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_SHARE_DELETE 4
#define CREATE_ALWAYS 2
static inline HANDLE CreateFileA(const char *p, DWORD access_, DWORD share, void *sa, DWORD how, DWORD attr, HANDLE t) {   // GENERIC_WRITE + CREATE_ALWAYS only
    (void)access_; (void)share; (void)sa; (void)how; (void)attr; (void)t;
    return (HANDLE)(intptr_t)open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
}
typedef struct { DWORD Offset; } OVERLAPPED;
static inline BOOL WriteFile(HANDLE h, const void *p, DWORD n, DWORD *w, OVERLAPPED *o) {   // at an offset only (safe in a crash handler)
    ssize_t k = pwrite((int)(intptr_t)h, p, n, o->Offset);
    *w = k > 0 ? (DWORD)k : 0;
    return k == (ssize_t)n;
}
#define FILE_MAP_READ 4
static inline HANDLE CreateFileMappingA(HANDLE f, void *sa, DWORD prot, DWORD hi, DWORD lo, const char *name) { (void)sa; (void)prot; (void)hi; (void)lo; (void)name; return (HANDLE)((uintptr_t)f + 1 | 1ull << 41); }
static inline void *MapViewOfFile(HANDLE m, DWORD access_, DWORD hi, DWORD lo, SIZE_T n) {
    (void)access_; (void)hi; (void)lo;
    void *p = mmap(NULL, n, PROT_READ, MAP_SHARED, (int)((uint32_t)(uintptr_t)m - 1), 0);
    return p == MAP_FAILED ? NULL : p;
}
static inline BOOL CloseHandle(HANDLE h) {   // thread clocks (1<<40) and mappings (1<<41) hold nothing
    return (uintptr_t)h >> 40 ? 1 : !close((int)(intptr_t)h);
}
#define _get_osfhandle(fd) ((intptr_t)(fd))
#define _fileno fileno
#define _fseeki64 fseeko
#define _ftelli64 ftello
#define _stricmp strcasecmp
#define _strnicmp strncasecmp

// ---- functions looked up by name: none (each caller has its answer for a Windows without them)
static inline HMODULE GetModuleHandleA(const char *n) { (void)n; return NULL; }
static inline HMODULE GetModuleHandleW(const wchar_t *n) { (void)n; return NULL; }
static inline void *GetProcAddress(HMODULE m, const char *n) { (void)m; (void)n; return NULL; }
