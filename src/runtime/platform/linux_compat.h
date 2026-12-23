// What glibc before 2.38 lacks (included via runtime/platform.h on Linux only): the AppImage is built against
// Ubuntu 22.04's glibc 2.35 (no strlcpy / strlcat until 2.38, no arc4random until 2.36).
#pragma once
#include <stdint.h>
#include <string.h>
#include <sys/random.h>

#if !__GLIBC_PREREQ(2, 38)
static inline size_t strlcpy(char *d, const char *s, size_t n) {
    size_t len = strlen(s);
    if (n) {
        size_t k = len < n - 1 ? len : n - 1;
        memcpy(d, s, k);
        d[k] = 0;
    }
    return len;
}
static inline size_t strlcat(char *d, const char *s, size_t n) {
    size_t dl = strnlen(d, n);
    if (dl == n) return n + strlen(s);
    return dl + strlcpy(d + dl, s, n - dl);
}
#endif

#if !__GLIBC_PREREQ(2, 36)
static inline uint32_t arc4random(void) {
    uint32_t v = 0;
    while (getrandom(&v, sizeof v, 0) != sizeof v) {}
    return v;
}
static inline uint32_t arc4random_uniform(uint32_t n) {
    if (n < 2) return 0;
    uint32_t min = -n % n, r;  // reject the low values that would bias the modulo
    do r = arc4random(); while (r < min);
    return r % n;
}
#endif

// [UIT 0573] The Windows C runtime names the host code uses, by their POSIX equivalents.
#include <fcntl.h>
#include <stdlib.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#ifndef O_BINARY
#define O_BINARY 0   // (every file is binary here)
#endif
#ifndef LOCALE_NAME_MAX_LENGTH
#define LOCALE_NAME_MAX_LENGTH 85
#endif
#define _stricmp strcasecmp
static inline int uit_chsize_s(int fd, long long n) { return ftruncate(fd, (off_t)n) ? -1 : 0; }
#define _chsize_s uit_chsize_s
static inline void *uit_aligned_malloc(size_t n, size_t align) { void *p; return posix_memalign(&p, align, n) ? NULL : p; }
#define _aligned_malloc uit_aligned_malloc
#define _aligned_free free
static inline int uit_localtime_s(struct tm *out, const time_t *t) { return localtime_r(t, out) ? 0 : -1; }
static inline int uit_gmtime_s(struct tm *out, const time_t *t) { return gmtime_r(t, out) ? 0 : -1; }
#define localtime_s uit_localtime_s
#define gmtime_s uit_gmtime_s
#define _mkgmtime timegm
