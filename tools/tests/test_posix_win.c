// [UIT 0573] Linux only: src/runtime/platform/posix (the Windows calls of the renderer on Linux): the lock under load,
// SHA-256 against known answers, the low allocator, the memory query, the journal's write at an offset.
//   cc -O2 -Wall -Isrc/runtime/platform/posix tools/tests/test_posix_win.c src/runtime/platform/posix/posix.c -lpthread -o /tmp/posix_win && /tmp/posix_win
#include "bcrypt.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d %s\n", __LINE__, #c); fails++; } } while (0)
static SRWLOCK L;
static volatile long a, b;
static _Atomic int readers, writers, bad;
static void *work(void *p) {
    unsigned r = (unsigned)(uintptr_t)p;
    for (int i = 0; i < 200000; i++) {
        r = r * 1103515245 + 12345;
        if ((r >> 16) % 8 == 0) {
            AcquireSRWLockExclusive(&L);
            if (writers++ || readers) bad++;
            a++; b++;
            writers--;
            ReleaseSRWLockExclusive(&L);
        } else {
            if ((r >> 20) & 1 || !TryAcquireSRWLockShared(&L)) AcquireSRWLockShared(&L);
            readers++;
            if (writers || a != b) bad++;
            readers--;
            ReleaseSRWLockShared(&L);
        }
    }
    return NULL;
}
static int sha_is(const char *s, size_t n, size_t step, const char *want) {
    BCRYPT_HASH_HANDLE h; uint8_t d[32]; char x[65];
    BCryptCreateHash(NULL, &h, NULL, 0, NULL, 0, 0);
    for (size_t i = 0; i < n; i += step) BCryptHashData(h, (PUCHAR)s + i, n - i < step ? n - i : step, 0);
    BCryptFinishHash(h, d, 32, 0);
    for (int i = 0; i < 32; i++) sprintf(x + 2 * i, "%02x", d[i]);
    return !strcmp(x, want);
}
int main(void) {
    pthread_t t[8];
    for (int i = 0; i < 8; i++) pthread_create(&t[i], NULL, work, (void *)(uintptr_t)(i + 1));
    for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
    CHECK(!bad && a == b && a > 0 && !L.Ptr);
    CHECK(TryAcquireSRWLockExclusive(&L) && !TryAcquireSRWLockShared(&L) && !TryAcquireSRWLockExclusive(&L));
    ReleaseSRWLockExclusive(&L);
    CHECK(TryAcquireSRWLockShared(&L) && TryAcquireSRWLockShared(&L) && !TryAcquireSRWLockExclusive(&L));
    ReleaseSRWLockShared(&L); ReleaseSRWLockShared(&L);
    CHECK(!L.Ptr);

    CHECK(sha_is("", 0, 1, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CHECK(sha_is("abc", 3, 1, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    static const char *q = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(sha_is(q, 56, 7, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    static char m[1000000]; memset(m, 'a', sizeof m);
    for (size_t s = 1; s < 200000; s = s * 7 + 1) CHECK(sha_is(m, sizeof m, s, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));

    uint8_t *p = VirtualAlloc(NULL, 100000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE), *r = VirtualAlloc(NULL, 1 << 30, MEM_RESERVE, PAGE_NOACCESS);
    CHECK(p && r && (uintptr_t)p < 1ull << 39 && (uintptr_t)r < 1ull << 39 && !((uintptr_t)p & 0xffff));
    p[0] = p[99999] = 1;
    MEMORY_BASIC_INFORMATION mi;
    CHECK(VirtualQuery(p + 5000, &mi, sizeof mi) && mi.State == MEM_COMMIT && mi.Protect == PAGE_READWRITE);
    CHECK(VirtualQuery(r, &mi, sizeof mi) && mi.State != MEM_COMMIT && mi.Protect == PAGE_NOACCESS);
    CHECK(VirtualQuery(m, &mi, sizeof mi) && mi.State == MEM_COMMIT);
    CHECK(VirtualFree(p, 0, MEM_RELEASE) && !VirtualFree(p, 0, MEM_RELEASE) && VirtualQuery(p, &mi, sizeof mi) && mi.State == MEM_FREE);
    VirtualFree(r, 0, MEM_RELEASE);

    char path[] = "/tmp/posix_win_XXXXXX", got[8] = "", to[64];
    close(mkstemp(path));
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD w; OVERLAPPED o = {3};
    CHECK(WriteFile(h, "xy", 2, &w, &o) && w == 2);
    o.Offset = 0; CHECK(WriteFile(h, "abc", 3, &w, &o));
    CHECK(CloseHandle(h));
    FILE *f = fopen(path, "rb"); CHECK(fread(got, 1, 5, f) == 5 && !memcmp(got, "abcxy", 5));
    HANDLE map = CreateFileMappingA((HANDLE)_get_osfhandle(_fileno(f)), NULL, PAGE_READONLY, 0, 5, NULL);
    const char *v = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 5);
    CHECK(v && !memcmp(v, "abcxy", 5) && CloseHandle(map));
    fclose(f);
    snprintf(to, sizeof to, "%s.b", path);
    CHECK(MoveFileExA(path, to, 0) && GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES && GetFileAttributesA("/tmp") & FILE_ATTRIBUTE_DIRECTORY);
    CHECK(DeleteFileA(to));

    FILETIME c, x, k, u; HANDLE me;
    CHECK(DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &me, 0, 0, 0) && GetThreadTimes(me, &c, &x, &k, &u) && u.dwLowDateTime);
    MEMORYSTATUSEX ms = {sizeof ms}; CHECK(GlobalMemoryStatusEx(&ms) && ms.ullTotalPhys > 1 << 28 && ms.ullAvailPhys <= ms.ullTotalPhys);
    printf(fails ? "%d FAILED\n" : "ok\n", fails);
    return fails != 0;
}
