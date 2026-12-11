/* [UIT 0481] Play time across runs: the pieces both the game (src/host/uit_playtime.c) and the launcher (Play tab)
 * use. No C library beyond integers, so the launcher (no C++ standard library) can include it. The file is
 * <profile>/playtime.txt holding "total_seconds <n>" (a UTF-8 byte order mark before it and a line end after it are
 * accepted). */
#ifndef UIT_PLAYTIME_H
#define UIT_PLAYTIME_H
#include <stddef.h>
#include <stdint.h>

#define UIT_PT_TICK_CAP_MS 2000                          /* one tick adds at most this (a PC that slept adds 2 s) */
#define UIT_PT_SAVE_EVERY_MS 30000
#define UIT_PT_TOTAL_CAP_S (100ull * 365 * 24 * 3600)    /* larger: a damaged file */

/* 1 and *secs: text reads as a play time file; 0: it does not (damaged) */
static inline int uit_pt_parse(const char *t, size_t n, uint64_t *secs) {
    static const char key[] = "total_seconds";
    size_t i = 0;
    if (n >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF) i = 3;
    for (size_t k = 0; k < sizeof key - 1; k++, i++)
        if (i >= n || t[i] != key[k]) return 0;
    if (i >= n || t[i] != ' ') return 0;
    while (i < n && t[i] == ' ') i++;
    uint64_t v = 0;
    size_t d = 0;
    for (; i < n && t[i] >= '0' && t[i] <= '9'; i++, d++) {
        v = v * 10 + (uint64_t)(t[i] - '0');
        if (v > UIT_PT_TOTAL_CAP_S) return 0;
    }
    if (!d) return 0;
    if (i < n && t[i] == '\r') i++;
    if (i < n && t[i] == '\n') i++;
    if (i != n) return 0;
    *secs = v;
    return 1;
}
/* "total_seconds <n>\n" into b (at least 40 bytes); its length */
static inline size_t uit_pt_format(char *b, uint64_t secs) {
    static const char key[] = "total_seconds ";
    size_t n = 0;
    for (; key[n]; n++) b[n] = key[n];
    char dg[24];
    int k = 0;
    do dg[k++] = (char)('0' + secs % 10), secs /= 10; while (secs);
    while (k) b[n++] = dg[--k];
    b[n++] = '\n';
    b[n] = 0;
    return n;
}
/* the milliseconds one wake adds: dt since the last wake, only with the window focused and a frame shown meanwhile */
static inline uint64_t uit_pt_tick(uint64_t dt_ms, int focused, int frame_shown) {
    if (!focused || !frame_shown) return 0;
    return dt_ms > UIT_PT_TICK_CAP_MS ? UIT_PT_TICK_CAP_MS : dt_ms;
}
/* "12 h 05 min", "5 min", "under a minute" into b (at least 32 bytes) */
static inline void uit_pt_text(char *b, uint64_t secs) {
    uint64_t h = secs / 3600, m = secs / 60 % 60;
    size_t n = 0;
    char dg[24];
    int k = 0;
    if (secs < 60) {
        static const char s[] = "under a minute";
        for (; s[n]; n++) b[n] = s[n];
        b[n] = 0;
        return;
    }
    if (h) {
        do dg[k++] = (char)('0' + h % 10), h /= 10; while (h);
        while (k) b[n++] = dg[--k];
        b[n++] = ' ', b[n++] = 'h', b[n++] = ' ';
        b[n++] = (char)('0' + m / 10);
    } else if (m >= 10) b[n++] = (char)('0' + m / 10);
    b[n++] = (char)('0' + m % 10);
    b[n++] = ' ', b[n++] = 'm', b[n++] = 'i', b[n++] = 'n';
    b[n] = 0;
}
#ifdef __cplusplus
extern "C" {
#endif
/* the game side (uit_playtime.c): start the counting thread (not for headless runs); save now (at exit) */
void uit_playtime_start(void);
void uit_playtime_save(void);
#ifdef __cplusplus
}
#endif
#endif
