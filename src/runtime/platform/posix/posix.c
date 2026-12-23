// [UIT 0573] Linux: the parts of posix/windows.h and posix/bcrypt.h that are more than a line.
#include "bcrypt.h"

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
// Blocks between 128 GiB and 2^39, above the guest window, each with a free page after it.
#define LOW_FROM 0x2000000000ull
#define LOW_TO 0x8000000000ull
typedef struct { uint8_t *p; size_t n; int access; } Block;
static Block blocks[1024];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;

void *uit_low_alloc(size_t n, int access_) {
    static uint64_t next = LOW_FROM;
    n = (n + 0xffff) & ~(size_t)0xffff;
    if (!n || n > LOW_TO - LOW_FROM) { errno = EINVAL; return NULL; }
    void *got = NULL;
    pthread_mutex_lock(&mu);
    Block *b = NULL;
    for (int i = 0; i < 1024 && !b; i++) if (!blocks[i].p) b = &blocks[i];
    for (int tries = 0; b && tries < 4096 && !got; tries++) {
        if (next + n > LOW_TO) next = LOW_FROM;
        void *p = mmap((void *)(uintptr_t)next, n, access_ ? PROT_READ | PROT_WRITE : PROT_NONE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (p != MAP_FAILED && (uint64_t)(uintptr_t)p != next) { munmap(p, n); p = MAP_FAILED; }   // a kernel before 4.17: only a hint
        if (p != MAP_FAILED) { got = p; *b = (Block){p, n, access_}; }
        next += n + 0x10000;
    }
    pthread_mutex_unlock(&mu);
    return got;
}
int uit_low_free(void *p) {
    int ok = 0;
    pthread_mutex_lock(&mu);
    for (int i = 0; p && i < 1024; i++) if (blocks[i].p == p) { ok = !munmap(p, blocks[i].n); blocks[i] = (Block){0}; break; }
    pthread_mutex_unlock(&mu);
    return ok;
}
int uit_low_query(const void *p, MEMORY_BASIC_INFORMATION *mi) {
    uintptr_t a = (uintptr_t)p & ~(uintptr_t)4095;
    *mi = (MEMORY_BASIC_INFORMATION){(void *)a, 4096, MEM_COMMIT, PAGE_READWRITE};
    pthread_mutex_lock(&mu);
    for (int i = 0; i < 1024; i++)
        if (blocks[i].p && a >= (uintptr_t)blocks[i].p && a < (uintptr_t)blocks[i].p + blocks[i].n) {
            mi->RegionSize = (uintptr_t)blocks[i].p + blocks[i].n - a;
            if (!blocks[i].access) mi->State = MEM_RESERVE, mi->Protect = PAGE_NOACCESS;
            pthread_mutex_unlock(&mu);
            return 1;
        }
    pthread_mutex_unlock(&mu);
    unsigned char v;
    if (mincore((void *)a, 4096, &v)) mi->State = MEM_FREE, mi->Protect = PAGE_NOACCESS;   // nothing mapped there
    return 1;
}
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX *m) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    unsigned long long total = 0, avail = 0, stotal = 0, sfree = 0, v;
    for (char l[128]; fgets(l, sizeof l, f);) {
        if (sscanf(l, "MemTotal: %llu", &v) == 1) total = v;
        else if (sscanf(l, "MemAvailable: %llu", &v) == 1) avail = v;
        else if (sscanf(l, "SwapTotal: %llu", &v) == 1) stotal = v;
        else if (sscanf(l, "SwapFree: %llu", &v) == 1) sfree = v;
    }
    fclose(f);
    m->ullTotalPhys = total << 10; m->ullAvailPhys = avail << 10;
    m->ullTotalPageFile = (total + stotal) << 10; m->ullAvailPageFile = (avail + sfree) << 10;
    m->dwMemoryLoad = total ? (DWORD)((total - avail) * 100 / total) : 0;
    return total != 0;
}

// ---- SHA-256 (FIPS 180-4)
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))
static void block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64], a[8];
    for (int i = 0; i < 16; i++) { memcpy(&w[i], p + 4 * i, 4); w[i] = __builtin_bswap32(w[i]); }
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + w[i - 7] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ w[i - 15] >> 3) + (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(a, h, sizeof a);
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = a[7] + (ROR(a[4], 6) ^ ROR(a[4], 11) ^ ROR(a[4], 25)) + ((a[4] & a[5]) ^ (~a[4] & a[6])) + K[i] + w[i];
        uint32_t t2 = (ROR(a[0], 2) ^ ROR(a[0], 13) ^ ROR(a[0], 22)) + ((a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]));
        memmove(a + 1, a, 28);
        a[4] += t1; a[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += a[i];
}
void uit_sha256_init(uit_sha256 *s) {
    *s = (uit_sha256){{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}, 0, {0}};
}
void uit_sha256_add(uit_sha256 *s, const void *p, size_t n) {
    const uint8_t *q = p;
    while (n) {
        size_t at = s->n & 63, k = 64 - at < n ? 64 - at : n;
        if (!at && n >= 64) { block(s->h, q); k = 64; }
        else { memcpy(s->b + at, q, k); if (at + k == 64) block(s->h, s->b); }
        s->n += k; q += k; n -= k;
    }
}
void uit_sha256_end(uit_sha256 *s, uint8_t out[32]) {
    uint64_t bits = __builtin_bswap64(s->n * 8);
    uint8_t pad[72] = {0x80};
    size_t k = 64 - (s->n + 8) % 64;
    memcpy(pad + k, &bits, 8);
    uit_sha256_add(s, pad, k + 8);
    for (int i = 0; i < 8; i++) { uint32_t v = __builtin_bswap32(s->h[i]); memcpy(out + 4 * i, &v, 4); }
}
