// see README.md
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
inline void *operator new(size_t, void *p) noexcept { return p; }
namespace std {
using ::int8_t; using ::int16_t; using ::int32_t; using ::int64_t; using ::uint8_t; using ::uint16_t; using ::uint32_t; using ::uint64_t; using ::size_t;
using ::memcpy; using ::memset;
inline float sqrt(float v) { return __builtin_sqrtf(v); }
inline double sqrt(double v) { return __builtin_sqrt(v); }
inline float rint(float v) { return __builtin_rintf(v); }
inline double rint(double v) { return __builtin_rint(v); }
template <class T> constexpr const T &min(const T &a, const T &b) { return b < a ? b : a; }
template <class T> constexpr const T &max(const T &a, const T &b) { return a < b ? b : a; }
template <class A, class B> inline constexpr bool is_same_v = false;
template <class A> inline constexpr bool is_same_v<A, A> = true;
template <class T> struct remove_reference { using type = T; };
template <class T> struct remove_reference<T &> { using type = T; };
template <class T> struct remove_reference<T &&> { using type = T; };
template <class T> constexpr T &&forward(typename remove_reference<T>::type &t) noexcept { return static_cast<T &&>(t); }
template <class T, class... A> T *construct_at(T *p, A &&...a) { return ::new (static_cast<void *>(p)) T(std::forward<A>(a)...); }
template <class T> struct numeric_limits;
template <> struct numeric_limits<float> { static constexpr float epsilon() { return __FLT_EPSILON__; } };
struct ostream { template <class T> ostream &operator<<(const T &) { return *this; } };
inline ostream cerr;
inline constexpr char endl = '\n';
}
