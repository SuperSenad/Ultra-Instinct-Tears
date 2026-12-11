// [UIT 0487] The few C++ standard library pieces AMD's FidelityFX SDK sources use (std::mutex, std::shared_mutex,
// std::lock_guard, std::popcount, and outside Windows std::wstring_convert for debug names), for the game's builder,
// whose libc++ ships only the headers the rest of the game needs. Only the SDK's sources see these headers
// (tools/build_game.py puts this folder first on their include path). Not AMD's code; same licence as the game.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include <float.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif
#if __has_include(<__new/placement_new_delete.h>)
#include <__new/placement_new_delete.h>
#else
inline void *operator new(size_t, void *p) noexcept { return p; }
#endif

namespace std {
#ifdef _WIN32
class mutex {
    SRWLOCK l_ = SRWLOCK_INIT;
public:
    mutex() = default;
    mutex(const mutex &) = delete;
    void lock() { AcquireSRWLockExclusive(&l_); }
    void unlock() { ReleaseSRWLockExclusive(&l_); }
};
class shared_mutex {
    SRWLOCK l_ = SRWLOCK_INIT;
public:
    shared_mutex() = default;
    shared_mutex(const shared_mutex &) = delete;
    void lock() { AcquireSRWLockExclusive(&l_); }
    void unlock() { ReleaseSRWLockExclusive(&l_); }
    void lock_shared() { AcquireSRWLockShared(&l_); }
    void unlock_shared() { ReleaseSRWLockShared(&l_); }
};
#else
class mutex {
    pthread_mutex_t m_ = PTHREAD_MUTEX_INITIALIZER;
public:
    mutex() = default;
    mutex(const mutex &) = delete;
    void lock() { pthread_mutex_lock(&m_); }
    void unlock() { pthread_mutex_unlock(&m_); }
};
class shared_mutex {
    pthread_rwlock_t l_ = PTHREAD_RWLOCK_INITIALIZER;
public:
    shared_mutex() = default;
    shared_mutex(const shared_mutex &) = delete;
    void lock() { pthread_rwlock_wrlock(&l_); }
    void unlock() { pthread_rwlock_unlock(&l_); }
    void lock_shared() { pthread_rwlock_rdlock(&l_); }
    void unlock_shared() { pthread_rwlock_unlock(&l_); }
};
#endif
template <class M> class lock_guard {
    M &m_;
public:
    explicit lock_guard(M &m) : m_(m) { m_.lock(); }
    ~lock_guard() { m_.unlock(); }
    lock_guard(const lock_guard &) = delete;
};
inline int popcount(unsigned v) { return __builtin_popcount(v); }
inline int popcount(unsigned long v) { return __builtin_popcountl(v); }
inline int popcount(unsigned long long v) { return __builtin_popcountll(v); }
inline int popcount(unsigned char v) { return __builtin_popcount(v); }
inline int popcount(unsigned short v) { return __builtin_popcount(v); }
// the debug names' conversion (outside Windows): plain ASCII is all the SDK passes; other characters become '?'
template <class C> struct uit_str {
    C b[512];
    const C *c_str() const { return b; }
};
template <class W> struct codecvt_utf8 {};
template <class Cvt, class W> struct wstring_convert {
    uit_str<char> to_bytes(const W *s) const {
        uit_str<char> r; size_t i = 0;
        for (; s && s[i] && i < 511; i++) r.b[i] = s[i] < 128 ? (char)s[i] : '?';
        r.b[i] = 0; return r;
    }
    uit_str<W> from_bytes(const char *s) const {
        uit_str<W> r; size_t i = 0;
        for (; s && s[i] && i < 511; i++) r.b[i] = (W)(unsigned char)s[i];
        r.b[i] = 0; return r;
    }
};
}
