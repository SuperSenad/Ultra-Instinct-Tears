// [UIT 0582] [UIT 0583] The armor viewer (launcher/armor3d.cpp, armorgpu.cpp) with shapes and files MADE UP here: no game file is
// read or needed. The picture from the graphics card must be the one from the processor; without Vulkan that part is left out.
// built and run by tools/tests/run_armor3d.sh. "test_armor3d FOLDER" also writes the pictures there.
#include "armorgpu.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>
using namespace ut;
static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
typedef mini::string S;
static void w16(S &d, size_t o, unsigned v) { d[o] = (char)v, d[o + 1] = (char)(v >> 8); }
static void w32(S &d, size_t o, uint32_t v) { w16(d, o, v), w16(d, o + 2, v >> 16); }
static Bytes bytes(const S &s) { return {(unsigned char *)s.c_str(), s.size()}; }

// a texture file: one level of BC blocks, all the same
static S txtg(int w, int h, unsigned fmt, const unsigned char *block, int bpb) {
    int bx = (w + 3) / 4, by = (h + 3) / 4, gx = (bx * bpb + 63) / 64, v = by + by / 2, bh = v >= 128 ? 16 : v >= 64 ? 8 : v >= 32 ? 4 : v >= 16 ? 2 : 1;
    while (bh > 1 && by <= bh * 4) bh /= 2;
    S raw;
    raw.resize((size_t)((by + bh * 8 - 1) / (bh * 8)) * gx * bh * 512, 0);
    for (size_t i = 0; i < raw.size(); i++) raw[i] = (char)block[i % bpb];
    S z;
    z.resize(ZSTD_compressBound(raw.size()));
    z.resize(ZSTD_compress(&z[0], z.size(), raw.c_str(), raw.size(), 3));
    S d;
    d.resize(0x50 + 4 + 8, 0);
    w16(d, 0, 0x50), memcpy(&d[4], "6PK0", 4), w16(d, 8, w), w16(d, 10, h), w16(d, 12, 1), d[14] = 1, w32(d, 0x14, 0x030a0908), w16(d, 0x3c, fmt);
    d[0x52] = 0, w32(d, 0x54, (uint32_t)z.size());
    return d + z;
}
template <class F> static Tex3 texture(int n, F f) {
    Tex3 t;
    t.w = t.h = n;
    size_t total = 0;
    for (int x = n; x; x /= 2) t.off[t.levels++] = total, total += (size_t)x * x * 4;
    t.px = (unsigned char *)SDL_malloc(total);
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) f(x, y, t.px + (y * n + x) * 4);
    for (int l = 1, s = n; l < t.levels; l++, s /= 2)
        for (int y = 0; y < s / 2; y++) for (int x = 0; x < s / 2; x++) for (int k = 0; k < 4; k++) {
            const unsigned char *a = t.px + t.off[l - 1] + ((y * 2) * s + x * 2) * 4 + k;
            t.px[t.off[l] + (y * (s / 2) + x) * 4 + k] = (unsigned char)((a[0] + a[4] + a[s * 4] + a[s * 4 + 4] + 2) / 4);
        }
    return t;
}
// a ball, or with open: a bowl seen partly from inside
static Mesh3 ball(float cx, float cy, float r, int mat, bool open) {
    Mesh3 g;
    g.mat = mat;
    const int N = 48;
    for (int i = 0; i <= N; i++) for (int j = 0; j <= N; j++) {
        float a = i * 6.2831853f / N, b = (open ? 0.5f + 0.5f * j / N : (float)j / N) * 3.14159265f;
        Vert3 v = {};
        v.n[0] = sinf(b) * sinf(a), v.n[1] = cosf(b), v.n[2] = sinf(b) * cosf(a);
        v.p[0] = cx + r * v.n[0], v.p[1] = cy + r * v.n[1], v.p[2] = r * v.n[2];
        v.t[0] = cosf(a), v.t[2] = -sinf(a), v.t[3] = i % 2 ? 1.0f : 1.0f;
        v.u[0] = i * 3.0f / N, v.u[1] = j * 2.0f / N;
        g.v.push_back(v);
    }
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) {
        uint32_t a = i * (N + 1) + j, q[6] = {a, a + 1, a + N + 1, a + 1, a + N + 2, a + N + 1};
        for (uint32_t x : q) g.i.push_back(x);
    }
    return g;
}
int main(int argc, char **argv) {
    // textures: red in BC1, half red in BC5 (a bump), a hole
    static const unsigned char red[8] = {0x00, 0xf8, 0x00, 0x00, 0, 0, 0, 0}, hole[8] = {0, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}, bump[16] = {200, 200, 0, 0, 0, 0, 0, 0, 90, 90};
    Tex3 t;
    CHECK(txtg_read(bytes(txtg(64, 32, 0x202, red, 8)), &t) && t.w == 64 && t.h == 32 && t.levels == 7 && !t.cutout && t.px[0] == 255 && t.px[1] == 0 && t.px[3] == 255);
    CHECK(txtg_read(bytes(txtg(680, 680, 0x302, hole, 8)), &t) && t.w == 680 && t.cutout && t.px[3] == 0);
    CHECK(txtg_read(bytes(txtg(16, 16, 0x707, bump, 16)), &t) && t.px[0] == 200 && t.px[1] == 90 && !t.cutout);
    { S s = txtg(64, 64, 0x202, red, 8); for (size_t n = 0; n < s.size(); n++) CHECK(!txtg_read(bytes(s.substr(0, n)), &t) || n + 4 > s.size()); }
    CHECK(!txtg_read(bytes(txtg(64, 64, 0x909, red, 8)), &t));
    t.free();
    // rubbish is not a model, and does no harm
    { Model3 m; S why, s; s.resize(4096, 0); memcpy(&s[0], "FRES    ", 8); s[0xa] = 10; CHECK(!bfres_read(bytes(s), &m, &why) && !why.empty()); unsigned r = 1;
      for (int k = 0; k < 20000; k++) { for (int j = 0; j < 4; j++) r = r * 1103515245 + 12345, s[12 + (r >> 8) % 4000] = (char)(r >> 20); bfres_read(bytes(s), &m, &why); m.free(); } }

    {   // [UIT 0589] the parts of a build: the count, the names, nothing past the end
        S c;
        c.resize(kCaiSize, 0);
        memcpy(&c[0], "CmbAct", 6), c[9] = 2;
        for (int i = 0; i < 2; i++) { float one = 1, at = 2.5f; memcpy(&c[12 + i * 280], &one, 4), memcpy(&c[12 + i * 280 + 12], &at, 4); memcpy(&c[12 + i * 280 + 0x98], "SpObj_Fan_A", 11); }
        mini::vector<Part3> p;
        auto parts = [&](const S &x) { return cai_parts((const unsigned char *)x.c_str(), x.size(), &p); };
        CHECK(parts(c) && p.size() == 2 && p[1].actor == "SpObj_Fan_A" && p[0].m[3] == 2.5f);
        S e = c; e[9] = 22; CHECK(!parts(e));
        e = c, e[9] = 3; CHECK(!parts(e));                      // a part without a name
        e = c, e[12 + 0x98] = '/'; CHECK(!parts(e));            // not the name of a file
        CHECK(!parts(c.substr(0, 6000)));
    }

    {   // the table of dyes: 16 textures for the material "Cloth", the step of dye 3 missing (the one before counts)
        S d;
        d.resize(0x1000, 0);
        auto w64 = [&](size_t o, uint32_t v) { w32(d, o, v); };
        size_t text = 0x800;
        auto put = [&](const char *t) { size_t o = text; w16(d, o, (unsigned)strlen(t)), memcpy(&d[o + 2], t, strlen(t)), text += (strlen(t) + 4) & ~1ull; return (uint32_t)o; };
        memcpy(&d[0], "FRES    ", 8), memcpy(&d[0xf0], "FMAA", 4);
        w64(0xf8, put("Head_ftp")), w64(0xf0 + 0x28, 0x200), w64(0xf0 + 0x38, 0x400), w16(d, 0xf0 + 0x62, 1), w16(d, 0xf0 + 0x6c, 16);
        w64(0x200, put("Cloth")), w64(0x210, 0x300), w64(0x218, 0x320), w16(d, 0x234, 1), w16(d, 0x238, 1);
        w64(0x300, put("_a0")), w16(d, 0x308, 0);
        w64(0x320, 0x360), w64(0x328, 0x380), w16(d, 0x330, 0x4a), w16(d, 0x332, 15), w32(d, 0x344, 7);
        for (int i = 0, k = 0; i < 16; i++) { if (i != 3) d[0x360 + k] = (char)i, d[0x380 + k] = (char)(i - 7), k++; char t[24]; snprintf(t, sizeof t, "tex%d", i); w64(0x400 + i * 8, put(t)); }
        Model3 q;
        q.mat.push_back(Mat3()), q.mat[0].name = "Cloth";
        CHECK(dyes_read(bytes(d), "Head_ftp", &q) && q.mat[0].dyes.size() == 16 && q.mat[0].dyes[0] == "tex0" && q.mat[0].dyes[3] == "tex2" && q.mat[0].dyes[15] == "tex15");
        CHECK(!dyes_read(bytes(d), "Upper_ftp", &q));
        unsigned r = 7;
        for (int k = 0; k < 20000; k++) { S e = d; for (int j = 0; j < 3; j++) r = r * 1103515245 + 12345, e[0xf0 + (r >> 8) % 0x700] = (char)(r >> 20); dyes_read(bytes(e), "Head_ftp", &q); }
    }

    Model3 m;
    m.tex.push_back(texture(256, [](int x, int y, unsigned char *p) { bool c = (x / 32 + y / 32) & 1; p[0] = c ? 200 : 40, p[1] = c ? 60 : 110, p[2] = c ? 50 : 170, p[3] = 255; }));
    m.tex.push_back(texture(256, [](int x, int y, unsigned char *p) { p[0] = (unsigned char)(128 + 50 * sinf(x * 0.1963f)), p[1] = (unsigned char)(128 + 50 * sinf(y * 0.1963f)), p[2] = 0, p[3] = 255; }));
    m.tex.push_back(texture(64, [](int x, int, unsigned char *p) { p[0] = p[1] = p[2] = x < 32 ? 230 : 20, p[3] = 255; }));
    m.tex.push_back(texture(128, [](int x, int y, unsigned char *p) { int a = (x - 64) * (x - 64) + (y - 64) * (y - 64); p[0] = 90, p[1] = 170, p[2] = 70, p[3] = a < 45 * 45 ? 255 : 0; }));
    m.tex.back().cutout = true;
    Mat3 a, b, c;
    a.albedo = b.albedo = c.albedo = "made up";
    a.name = "ball", a.ta = 0, a.tn = 1, a.ts = 2;
    b.name = "bowl", b.ta = 0, b.wrap[0] = 1;
    c.name = "leaves", c.tint = 0.7f, c.ta = 3, c.skin = true;
    m.mat.push_back(a), m.mat.push_back(b), m.mat.push_back(c);
    m.mesh.push_back(ball(-1.1f, 0, 1, 0, false)), m.mesh.push_back(ball(1.1f, 0.4f, 1, 1, true)), m.mesh.push_back(ball(0, 1.5f, 0.7f, 2, false));
    m.lo[0] = -2.1f, m.lo[1] = -1, m.lo[2] = -1, m.hi[0] = 2.1f, m.hi[1] = 2.2f, m.hi[2] = 1;

    const Model3 *p = &m;
    int W = 640, H = 480;
    size_t n = (size_t)W * H * 4;
    unsigned char *x = (unsigned char *)malloc(n), *y = (unsigned char *)malloc(n), *z = (unsigned char *)malloc(n);
    View3 v;
    v.pitch = 0.5f, v.threads = 1;
    render3(&p, 1, v, W, H, true, x);
    v.threads = 7;
    render3(&p, 1, v, W, H, true, y);
    CHECK(!memcmp(x, y, n));                          // the number of threads changes nothing
    int seen = 0;
    for (size_t i = 3; i < n; i += 4) seen += x[i] == 255;
    CHECK(seen > W * H / 6 && x[3] == 0);
    m.mat[0].hidden = true;
    render3(&p, 1, v, W, H, true, y);
    CHECK(memcmp(x, y, n) != 0);
    m.mat[0].hidden = false;
    Model3 over;
    over.covers.push_back("G_Head"), m.mat[2].groups.push_back("G_Head");
    Model3 *both[2] = {&m, &over};
    wear3(both, 2);
    CHECK(m.mat[2].hidden && !m.mat[0].hidden);
    wear3(both, 1);
    CHECK(!m.mat[2].hidden);

    {   // bones: one lifts the bowl a little and turns it, by an animation of two keys; half way is half way
        Bone3 root, top;
        for (Bone3 *q : {&root, &top}) { for (int i = 0; i < 3; i++) q->s[i] = 1, q->r[i] = 0, q->t[i] = 0; q->r[3] = 1; float u[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}; memcpy(q->undo, u, sizeof u); }
        root.name = "Root", top.name = "Top", top.parent = 0;
        m.bone.push_back(root), m.bone.push_back(top);
        for (Mesh3 &g : m.mesh) { g.rest = g.v; for (size_t i = 0; i < g.v.size(); i++) { Hold3 h = {}; h.bone[0] = &g == &m.mesh[1] ? 1 : 0, h.w[0] = 1; g.hold.push_back(h); } }
        Anim3 an;
        an.frames = 10;
        Track3 t;
        t.bone = "Top", t.has[1] = t.has[2] = true;
        Curve3 up, turn;
        up.at = 7, up.n = 2, up.t.push_back(0), up.t.push_back(10), up.c.push_back(0), up.c.push_back(0.4f), up.c.push_back(0.4f), up.c.push_back(0);
        turn.at = 4, turn.n = 4, turn.t.push_back(0), turn.t.push_back(10);
        for (float q : {0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f}) turn.c.push_back(q);
        t.curve.push_back(up), t.curve.push_back(turn), an.track.push_back(t);
        Pose3 ps;
        ps.a = &an, ps.ta = 5;
        m.pose(ps);
        const Vert3 &r0 = m.mesh[1].rest[10], &v0 = m.mesh[1].v[10];
        CHECK(fabsf(v0.p[1] - r0.p[1] - 0.2f) < 1e-4f && fabsf(v0.p[0] - (r0.p[0] * cosf(0.5f) + r0.p[2] * sinf(0.5f))) < 1e-4f);
        CHECK(!memcmp(m.mesh[0].v[10].p, m.mesh[0].rest[10].p, 12));
        ps.b = &an, ps.tb = 0, ps.mix = 0.5f;           // half gone over into its start
        m.pose(ps);
        CHECK(fabsf(m.mesh[1].v[10].p[1] - r0.p[1] - 0.1f) < 1e-4f);
        ps.mix = 0;
        m.pose(ps);
    }
    SDL_Init(SDL_INIT_VIDEO);
    ArmorGpu g;
    if (!g.open()) printf("no graphics card here (%s): that part is left out\n", SDL_GetError());
    else for (int k = 0; k < 4; k++) {
        if (k == 1) for (Mesh3 &q : m.mesh) q.rest = q.v;   // (stays where it was put)
        if (k == 2) m.pose(Pose3());                      // moved after the card has it: it must follow
        v.yaw = k * 1.7f, v.pitch = k == 3 ? -0.8f : 0.5f, v.zoom = k == 2 ? 2.0f : 1.0f;
        render3(&p, 1, v, W, H, true, x);
        CHECK(g.render(&p, 1, v, W, H, z));
        Uint64 t0 = SDL_GetTicksNS();
        g.render(&p, 1, v, W, H, z);
        double ms = (SDL_GetTicksNS() - t0) / 1e6;
        long long sum = 0, cnt = 0, far = 0, hole_ = 0;
        for (size_t i = 0; i < n; i += 4) {
            hole_ += (x[i + 3] == 255 && z[i + 3] == 0) || (x[i + 3] == 0 && z[i + 3] == 255);
            if (x[i + 3] < 255 || z[i + 3] < 255) continue;
            int e = 0;
            for (int j = 0; j < 3; j++) e += abs(x[i + j] - z[i + j]);
            sum += e, cnt++, far += e > 90;
        }
        printf("card and processor, view %d: %.2f of 255 apart on average, %.2f%% far apart, %lld pixels only in one, %.1f ms\n", k, sum / 3.0 / (cnt ? cnt : 1), 100.0 * far / (cnt ? cnt : 1), hole_, ms);
        CHECK(cnt > 1000 && sum / 3.0 / cnt < 4 && far * 100 < cnt * 2 && hole_ < W * H / 500);
        if (argc > 1) for (int j = 0; j < 2; j++) {
            SDL_Surface *s = SDL_CreateSurfaceFrom(W, H, SDL_PIXELFORMAT_RGBA32, j ? z : x, W * 4);
            char name[300];
            snprintf(name, sizeof name, "%s/view%d-%s.png", argv[1], k, j ? "card" : "processor");
            SDL_SavePNG(s, name), SDL_DestroySurface(s);
        }
    }
    g.close();
    printf("%d checks, %d failed\n", checks, fails);
    free(x), free(y), free(z);
    return fails != 0;
}
