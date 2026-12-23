// [UIT 0573] Linux: the SHA-256 part of Windows' CNG that vkb_shader.c names its shaders with (posix.c has the hash).
#pragma once
#include "windows.h"
typedef void *BCRYPT_ALG_HANDLE;
typedef struct { uint32_t h[8]; uint64_t n; uint8_t b[64]; } uit_sha256, *BCRYPT_HASH_HANDLE;
#define BCRYPT_SHA256_ALGORITHM NULL
void uit_sha256_init(uit_sha256 *s);
void uit_sha256_add(uit_sha256 *s, const void *p, size_t n);
void uit_sha256_end(uit_sha256 *s, uint8_t out[32]);
static inline int BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *a, const void *name, const void *impl, ULONG f) { (void)name; (void)impl; (void)f; *a = NULL; return 0; }
static inline int BCryptCreateHash(BCRYPT_ALG_HANDLE a, BCRYPT_HASH_HANDLE *h, PUCHAR o, ULONG no, PUCHAR s, ULONG ns, ULONG f) {
    (void)a; (void)o; (void)no; (void)s; (void)ns; (void)f;
    static __thread uit_sha256 one;   // one hash at a time per thread (its only caller finishes before the next)
    uit_sha256_init(&one); *h = &one; return 0;
}
#define BCryptHashData(h, p, n, f) (uit_sha256_add(h, p, n), 0)
#define BCryptFinishHash(h, out, n, f) (uit_sha256_end(h, out), 0)
#define BCryptDestroyHash(h) ((void)(h))
