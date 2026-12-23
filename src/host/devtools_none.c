// [UIT 0573] Linux: the CPU profiler (profiler.c) and the memory watch (watch.c) are built on Windows calls (suspending
// threads, dbghelp, guard pages) and are left out there; perf and gdb do both jobs. The same functions, doing nothing.
#include <stdio.h>
#include "host.h"
void runtime_profiler_guest_thread(void) {}
void runtime_profiler_start(void) {}
void runtime_profiler_stop(void) {}
void runtime_profiler_finish(unsigned max_ms) { (void)max_ms; }
uint64_t runtime_symbolize(uint64_t rip, char *out, size_t n) { snprintf(out, n, "%#llx", (unsigned long long)rip); return rip; }
void runtime_watch_tick(uint64_t present) { (void)present; }
void runtime_profiler_frame(uint64_t now_ns) { (void)now_ns; }
