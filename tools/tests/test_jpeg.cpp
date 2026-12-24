// [UIT 0586] launcher/jpeg.h: pictures of a file list against the RGB rows another reader made of them, and damaged files.
// build: c++ -std=c++17 -O1 -fno-exceptions -Ilauncher -I<SDL3>/include tools/tests/test_jpeg.cpp -L<SDL3>/lib -lSDL3 -o test_jpeg && ./test_jpeg
// With arguments: file.jpg file.rgb .... Without: the picture below.
#include "jpeg.h"
#include <stdio.h>
#include <stdlib.h>
static int bad;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static void damage(const unsigned char *b, size_t n) {
    unsigned char *c = (unsigned char *)malloc(n);
    unsigned r = 1;
    int w, h;
    for (int k = 0; k < 3000; k++) {
        memcpy(c, b, n);
        for (int j = 0; j < 1 + k % 4; j++) r = r * 1103515245 + 12345, c[(r >> 8) % (k & 1 ? n : n < 700 ? n : 700)] = (unsigned char)(r >> 20);
        size_t m = k % 5 ? n : (r >> 4) % n;
        unsigned char *e = (unsigned char *)malloc(m ? m : 1);   // (exactly as long: the sanitizer sees a read past the end)
        memcpy(e, c, m);
        SDL_free(ut::jpeg_rgba(e, m, &w, &h));
        free(e);
    }
    free(c);
}
int main(int argc, char **argv) {
    for (int i = 1; i + 1 < argc; i += 2) {
        size_t n, m;
        unsigned char *j = (unsigned char *)SDL_LoadFile(argv[i], &n), *t = (unsigned char *)SDL_LoadFile(argv[i + 1], &m);
        int w = 0, h = 0;
        unsigned char *o = ut::jpeg_rgba(j, n, &w, &h);
        CHECK(o && (size_t)w * h * 3 == m);
        if (!o || (size_t)w * h * 3 != m) { printf("  %s: %d x %d\n", argv[i], w, h); continue; }
        double s = 0;
        int most = 0;
        for (int k = 0; k < w * h; k++) for (int c = 0; c < 3; c++) { int d = abs(o[k * 4 + c] - t[k * 3 + c]); s += d; if (d > most) most = d; }
        printf("%s: %d x %d, on average %.3f apart, at most %d\n", argv[i], w, h, s / m, most);
        CHECK(s / m < 1.2);
        SDL_free(o);
        damage(j, n);
        SDL_free(j), SDL_free(t);
    }
    // 8 x 8, one component, every code of one bit: DC 0, end of block: middle gray
    static const unsigned char small[] = {0xff, 0xd8, 0xff, 0xdb, 0, 67, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
        0xff, 0xc0, 0, 11, 8, 0, 8, 0, 8, 1, 1, 0x11, 0, 0xff, 0xc4, 0, 20, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xc4, 0, 20, 0x10, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xda, 0, 8, 1, 1, 0, 0, 63, 0, 0x3f, 0xff, 0xd9};
    int w = 0, h = 0;
    unsigned char *o = ut::jpeg_rgba(small, sizeof small, &w, &h);
    CHECK(o && w == 8 && h == 8 && o[0] == 128 && o[63 * 4 + 2] == 128 && o[3] == 255);
    SDL_free(o);
    damage(small, sizeof small);
    puts(bad ? "test_jpeg: FAILED" : "test_jpeg: ok");
    return bad != 0;
}
