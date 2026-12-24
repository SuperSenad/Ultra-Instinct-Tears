// [UIT 0581] The save editor's picture reader (launcher/gamepics.cpp) against files MADE UP here: no game file is read or needed.
// built and run by tools/tests/run_gamepics.sh
// test_gamepics --sample FOLDER NAME=RRGGBB ... writes a made-up packed game folder with those pictures (tools/test_launcher.py).
#include "gamepics.h"
#include "gametext.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zdict.h>
#include <zstd.h>
using namespace ut;
static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
typedef mini::string S;
static void w32(S &d, size_t o, uint32_t v) { for (int i = 0; i < 4; i++) d[o + i] = (char)(v >> 8 * i); }
static void w64(S &d, size_t o, uint64_t v) { w32(d, o, (uint32_t)v), w32(d, o + 4, (uint32_t)(v >> 32)); }
// an ASTC block of one colour (a void extent), 16-bit channels
static void block(char *o, int r, int g, int b, int a) {
    static const unsigned char h[8] = {0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    memcpy(o, h, 8);
    int c[4] = {r, g, b, a};
    for (int i = 0; i < 4; i++) o[8 + i * 2] = o[9 + i * 2] = (char)c[i];
}
// w x h, block-linear with 1 << layout GOBs a block; pixel(x, y) in 4x4 blocks gives the colour
template <class F> static S bntx(int w, int h, int layout, F pixel, uint32_t fmt = 0x2d06) {
    int bx = (w + 3) / 4, by = (h + 3) / 4, gx = (bx * 16 + 63) / 64, bh = 1 << layout;
    while (bh > 1 && by <= bh * 4) bh /= 2;
    int rows = (by + bh * 8 - 1) / (bh * 8);
    size_t at = 0x1000;
    S d;
    d.resize(at + (size_t)rows * gx * bh * 512, 0);
    memcpy(&d[0], "BNTX", 4);
    size_t t = 0x200;
    memcpy(&d[t], "BRTI", 4);
    w32(d, t + 0x1c, fmt), w32(d, t + 0x24, w), w32(d, t + 0x28, h), w32(d, t + 0x34, layout);
    w64(d, t + 0x70, 0x600), w64(d, 0x600, at);
    for (int y = 0; y < by; y++)
        for (int x = 0; x < bx; x++) {   // the console's order, written the long way round: GOB by GOB, 16 bytes x 2 rows at a time
            int X = x * 16, g = (y / (bh * 8)) * gx * bh + (X / 64) * bh + (y % (bh * 8)) / 8, xx = X % 64, yy = y % 8, o = 0;
            o |= (xx & 15) | (yy & 1) << 4 | (xx & 16) << 1 | (yy & 6) << 5 | (xx & 32) << 3;
            unsigned c = pixel(x, y);
            block(&d[at + (size_t)g * 512 + o], c >> 24, c >> 16 & 255, c >> 8 & 255, c & 255);
        }
    return d;
}
static S zs(const S &d, const S &dict = S()) {
    S o;
    o.resize(ZSTD_compressBound(d.size()));
    ZSTD_CCtx *c = ZSTD_createCCtx();
    size_t n = ZSTD_compress_usingDict(c, &o[0], o.size(), d.c_str(), d.size(), dict.empty() ? nullptr : dict.c_str(), dict.size(), 3);
    ZSTD_freeCCtx(c);
    o.resize(n);
    return o;
}
static S sarc(const S &file) {
    S d;
    d.resize(0x40 + file.size(), 0);
    memcpy(&d[0], "SARC", 4), w32(d, 12, 0x40);
    d[0x1a] = 1;
    w32(d, 0x20 + 8, 0), w32(d, 0x20 + 12, (uint32_t)file.size());
    memcpy(&d[0x40], file.c_str(), file.size());
    return d;
}
static bool put(const S &path, const S &d) { return SDL_SaveFile(path.c_str(), d.c_str(), d.size()); }
struct F { S path, data; };
static void pack(const S &dir, mini::vector<F> f) {   // romfs.bin + runtime-index.bin
    for (size_t i = 0; i < f.size(); i++) for (size_t k = i + 1; k < f.size(); k++) if (strcmp(f[k].path.c_str(), f[i].path.c_str()) < 0) mini::swap(f[i], f[k]);
    S bin, ent, str;
    for (F &x : f) {
        while (bin.size() % 16) bin += '\0';
        S e;
        e.resize(24, 0);
        w64(e, 0, bin.size()), w64(e, 8, x.data.size()), w32(e, 16, (uint32_t)str.size()), w32(e, 20, (uint32_t)x.path.size() + 1);
        ent += e, bin += x.data, str += x.path, str += '\0';
    }
    S h = "TOTKRFS1";
    h.resize(24, 0);
    w64(h, 8, f.size()), w64(h, 16, 24 + ent.size());
    SDL_CreateDirectory(dir.c_str());
    put(dir + "/romfs.bin", bin), put(dir + "/runtime-index.bin", h + ent + str);
}
static S train(const S &sam, const mini::vector<size_t> &n) {
    S d;
    d.resize(8192);
    size_t k = ZDICT_trainFromBuffer(&d[0], d.size(), sam.c_str(), &n[0], (unsigned)n.size());
    if (ZDICT_isError(k)) return S();
    d.resize(k);
    return d;
}
int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "--sample")) {
        mini::vector<F> f;
        f.push_back({"Pack/ZsDic.pack.zs", zs(sarc("none"))});
        for (int i = 3; i < argc; i++) {
            const char *q = strchr(argv[i], '=');
            unsigned c = q ? (unsigned)strtoul(q + 1, nullptr, 16) : 0x808080;
            S name = q ? S(argv[i], q - argv[i]) : S(argv[i]);
            int kind = strstr(name.c_str(), "_Head") ? 0 : strstr(name.c_str(), "_Upper") ? 1 : strstr(name.c_str(), "_Lower") ? 2 : 3;
            // plain shapes: a hood, a shirt, trousers, a round thing
            f.push_back({"UI/Tex/Icon/" + name + ".bntx.zs", zs(bntx(256, 256, 3, [=](int x, int y) {
                double u = (x - 31.5) / 32, v = (y - 31.5) / 32, s = SDL_fabs(u);
                bool in = kind == 0 ? u * u + (v + .1) * (v + .1) < .5 && !(u * u * 3 + (v - .1) * (v - .1) < .16)
                        : kind == 1 ? (s < .42 && v > -.7 && v < .75) || (v > -.7 && v < -.7 + .55 && s < .85)
                        : kind == 2 ? s < .45 && v > -.75 && v < .8 && !(v > -.2 && s < .1) : u * u + v * v < .42;
                double l = .75 + .35 * -v;
                auto ch = [&](int sh) { double k = (c >> sh & 255) * l; return (unsigned)(k > 255 ? 255 : k); };
                return in ? ch(16) << 24 | ch(8) << 16 | ch(0) << 8 | 255u : 0u;
            }))});
        }
        pack(argv[2], f);
        return 0;
    }
    // a picture: every block where it belongs, at several sizes and block heights
    for (int k = 0; k < 5; k++) {
        static const int sz[5][3] = {{256, 256, 3}, {266, 266, 3}, {64, 64, 4}, {4, 4, 0}, {300, 40, 4}};
        int w0 = sz[k][0], h0 = sz[k][1], w = 0, h = 0;
        S d = bntx(w0, h0, sz[k][2], [](int x, int y) { return (unsigned)(x * 3 % 256) << 24 | (unsigned)(y * 3 % 256) << 16 | 77u << 8 | 255u; });
        unsigned char *px = nullptr;
        CHECK(bntx_rgba((const unsigned char *)d.c_str(), d.size(), &w, &h, &px) && w == w0 && h == h0);
        int bad = 0;
        for (int y = 0; px && y < h; y++) for (int x = 0; x < w; x++) { unsigned char *p = px + (y * w + x) * 4; bad += p[0] != x / 4 * 3 % 256 || p[1] != y / 4 * 3 % 256 || p[2] != 77 || p[3] != 255; }
        CHECK(!bad);
        SDL_free(px);
        // cut short, another format, rubbish: refused, or whole when only the padding at the end is gone; never read past the end
        px = nullptr;
        CHECK(!bntx_rgba((const unsigned char *)d.c_str(), 0x1000, &w, &h, &px) && !px);
        for (size_t n = 0; n < d.size(); n += 97) { S c(d.c_str(), n); unsigned char *q = nullptr; if (bntx_rgba((const unsigned char *)c.c_str(), n, &w, &h, &q)) CHECK(n > 0x1000); SDL_free(q); }
    }
    { S d = bntx(64, 64, 3, [](int, int) { return 0xffffffffu; }, 0x1a06); int w, h; unsigned char *px; CHECK(!bntx_rgba((const unsigned char *)d.c_str(), d.size(), &w, &h, &px)); }
    // the packed game folder, with a picture that needs the dictionary
    S dict;   // a real zstd dictionary needs its header: magic and id, then what ZSTD_loadDEntropy wants; training makes one
    {
        S sam; mini::vector<size_t> szs;
        for (int i = 0; i < 400; i++) { char t[96]; SDL_snprintf(t, sizeof t, "picture %d of an item, colour %d, set %d, level %d;", i, i * 7 % 13, i % 29, i % 5); sam += t; szs.push_back(strlen(t)); }
        dict = train(sam, szs);
    }
    CHECK(ZSTD_getDictID_fromDict(dict.c_str(), dict.size()) != 0);
    S one = bntx(64, 64, 3, [](int, int) { return 0x102030ffu; }), dir = S(SDL_getenv("TMPDIR") ? SDL_getenv("TMPDIR") : "/tmp") + "/uit-gamepics-test";
    mini::vector<F> f;
    f.push_back({"Pack/ZsDic.pack.zs", zs(sarc(dict))});
    f.push_back({"UI/Tex/Icon/B.bntx.zs", zs(one, dict)});
    f.push_back({"UI/Tex/Icon/A.bntx.zs", zs(one)});
    f.push_back({"UI/Tex/Icon/Broken.bntx.zs", "this is not a zstd file"});
    f.push_back({"zzz", "last"});
    pack(dir, f);
    {
        GameFiles g;
        CHECK(!g.open("") && !g.open(dir + "/nothing") && g.open(dir));
        Bytes b;
        CHECK(g.read("zzz", &b) && b.n == 4 && !memcmp(b.p, "last", 4));
        CHECK(!g.read("UI/Tex/Icon/C.bntx.zs", &b) && !g.read("zzzz", &b) && !g.read("A", &b));
        CHECK(g.read_zs("UI/Tex/Icon/A.bntx.zs", &b) && b.n == one.size() && !memcmp(b.p, one.c_str(), b.n));
        CHECK(g.read_zs("UI/Tex/Icon/B.bntx.zs", &b) && b.n == one.size() && !memcmp(b.p, one.c_str(), b.n));
        CHECK(!g.read_zs("UI/Tex/Icon/Broken.bntx.zs", &b));
        b.free();
    }
    {   // the thread: asked for, there a little later; a missing one says so; without the game nothing is asked for
        GamePics p;
        p.start(dir);
        SDL_Surface *s = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
        SDL_Renderer *r = SDL_CreateSoftwareRenderer(s);
        GamePics::State st;
        CHECK(!p.get(r, "A", &st) && st == GamePics::Loading);
        p.get(r, "B"), p.get(r, "Nope"), p.get(r, "Broken");
        for (int i = 0; i < 500 && (SDL_Delay(5), p.frame(r, 1), !p.settled()); i++) {}
        CHECK(p.get(r, "A", &st, 1) && st == GamePics::Ready && p.get(r, "B", &st, 1) && st == GamePics::Ready);
        CHECK(!p.get(r, "Nope", &st, 1) && st == GamePics::Missing && !p.get(r, "Broken", &st, 1) && st == GamePics::Missing);
        p.stop();
        GamePics q;
        q.start("");
        CHECK(!q.get(r, "A", &st) && st == GamePics::Off);
        q.stop();
        SDL_DestroyRenderer(r), SDL_DestroySurface(s);
    }
    {   // [UIT 0586] a photo that is not there, without the game; and texts: two labels in one bucket, a color code, a line break
        GamePics p;
        p.start("");
        GamePics::State st;
        CHECK(!p.get(nullptr, "photo:1|/nowhere/caption.sav", &st) && st == GamePics::Loading);
        for (int i = 0; i < 500 && (SDL_Delay(2), !p.settled()); i++) {}
        CHECK(!p.get(nullptr, "photo:1|/nowhere/caption.sav", &st) && st == GamePics::Missing);
        p.stop();
        S d;
        d.resize(0xe0, 0);
        auto w16 = [&](size_t o, unsigned v) { d[o] = (char)v, d[o + 1] = (char)(v >> 8); };
        memcpy(&d[0], "MsgStdBn", 8), w16(8, 0xfeff), d[0xc] = 1, w16(0xe, 2);
        memcpy(&d[0x20], "LBL1", 4), w32(d, 0x24, 34), w32(d, 0x30, 1), w32(d, 0x34, 2), w32(d, 0x38, 12);
        d[0x3c] = 6, memcpy(&d[0x3d], "Tower1", 6), w32(d, 0x43, 1), d[0x47] = 6, memcpy(&d[0x48], "Tower2", 6), w32(d, 0x4e, 0);
        memcpy(&d[0x60], "TXT2", 4), w32(d, 0x64, 60), w32(d, 0x70, 2), w32(d, 0x74, 12), w32(d, 0x78, 20);
        w16(0x7c, 'H'), w16(0x7e, 0xe9), w16(0x80, 0);
        unsigned t[] = {0x0e, 0, 3, 2, 7, 'B', '\n', 0x2019, 0x0f, 0, 3, 'C', 0};
        for (int i = 0; i < 13; i++) w16(0x84 + i * 2, t[i]);
        S got;
        auto add = [&](const S &l, const S &x) { got += l + "=" + x + ";"; };
        CHECK(msbt_read((const unsigned char *)d.c_str(), d.size(), add) && got == "Tower1=B \xE2\x80\x99" "C;Tower2=H\xC3\xA9;");
        unsigned r = 1;
        for (int k = 0; k < 40000; k++) {
            size_t n = k % 3 ? d.size() : (r >> 5) % d.size();
            unsigned char *e = (unsigned char *)malloc(n + 1);
            memcpy(e, d.c_str(), n);
            for (int j = 0; j < 3 && n; j++) r = r * 1103515245 + 12345, e[(r >> 8) % n] = (unsigned char)(r >> 20);
            r = r * 1103515245 + 12345;
            msbt_read(e, n, [](const S &, const S &) {});
            free(e);
        }
    }
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
