// [UIT 0582] see armor3d.h. The formats: an actor pack (SARC of BYML) names the model; the model is a BFRES (version 10) unpacked by
// uit-meshcodec, its triangles after the file itself; the textures are TXTG files in TexToGo; a dye is one frame of the
// animation Head_ftp / Upper_ftp / Lower_ftp in the armor's .anim.bfres, which swaps textures. Every offset is checked: a damaged
// file is a model that is not there.
#include "armor3d.h"
#include <math.h>
#include <string.h>
extern "C" {
#include "../src/gfx/tex/astc.h"
}
#include <zstd.h>

namespace ut {

// ---------------------------------------------------------------- reading
struct Rd {
    const unsigned char *p;
    size_t n;
    mutable bool bad = false;
    bool has(uint64_t o, uint64_t c) const { if (o > n || c > n - o) { bad = true; return false; } return true; }
    uint32_t u8(uint64_t o) const { return has(o, 1) ? p[o] : 0; }
    uint32_t u16(uint64_t o) const { return has(o, 2) ? p[o] | p[o + 1] << 8 : 0; }
    uint32_t u32(uint64_t o) const { return has(o, 4) ? p[o] | p[o + 1] << 8 | p[o + 2] << 16 | (uint32_t)p[o + 3] << 24 : 0; }
    uint64_t u64(uint64_t o) const { return u32(o) | (uint64_t)u32(o + 4) << 32; }
    float f32(uint64_t o) const { uint32_t v = u32(o); float f; memcpy(&f, &v, 4); return f; }
    mini::string str(uint64_t o) const { uint32_t c = o ? u16(o) : 0; return c && c < 512 && has(o + 2, c) ? mini::string((const char *)p + o + 2, c) : mini::string(); }
    mini::string cstr(uint64_t o) const {
        if (!has(o, 1)) return "";
        size_t e = (size_t)o;
        while (e < n && p[e]) e++;
        return mini::string((const char *)p + o, e - (size_t)o);
    }
};
static float half(uint32_t h) {
    uint32_t s = (h & 0x8000) << 16, e = h >> 10 & 31, m = h & 1023, r;
    if (e == 31) return 0;                                   // no such vertex
    if (!e) { float f = m * (1.0f / 16777216.0f); return s ? -f : f; }
    r = s | (e + 112) << 23 | m << 13;
    float f;
    memcpy(&f, &r, 4);
    return f;
}

// SARC: calls f(name, data, size) for every file
template <class F> static bool sarc_each(const Bytes &b, F f) {
    Rd r{b.p, b.n};
    if (b.n < 0x20 || memcmp(b.p, "SARC", 4)) return false;
    uint32_t data = r.u32(12), c = r.u16(0x1a), names = 0x20 + c * 16 + 8;
    for (uint32_t i = 0; i < c; i++) {
        uint64_t e = 0x20 + i * 16;
        uint32_t s = r.u32(e + 8), t = r.u32(e + 12);
        if (s > t || !r.has((uint64_t)data + s, t - s)) return false;
        f(r.cstr(names + (uint64_t)(r.u32(e + 4) & 0xffffff) * 4), b.p + data + s, (size_t)(t - s));
    }
    return !r.bad;
}
// BYML: a tree of maps, lists and texts; only what is asked for is read
struct By {
    Rd r;
    uint32_t type = 0, v = 0;
    static By open(const unsigned char *p, size_t n) {
        By b{{p, n}};
        if (n >= 16 && p[0] == 'Y' && p[1] == 'B' && b.r.u32(12)) b.v = b.r.u32(12), b.type = b.r.u8(b.v);
        return b;
    }
    mini::string at_table(uint32_t table, uint32_t i) const { return table && i < (r.u32(table) >> 8) ? r.cstr((uint64_t)table + r.u32(table + 4 + (uint64_t)i * 4)) : mini::string(); }
    uint32_t count() const { return type == 0xc0 || type == 0xc1 ? r.u32(v) >> 8 : 0; }
    By with(uint32_t t, uint32_t x) const { By b{{r.p, r.n}}; b.type = t, b.v = x; return b; }
    By key(const char *k) const {
        if (type != 0xc1) return with(0, 0);
        for (uint32_t i = 0, c = count(); i < c && !r.bad; i++) {
            uint64_t e = v + 4 + (uint64_t)i * 8;
            uint32_t q = r.u32(e);
            if (at_table(r.u32(4), q & 0xffffff) == k) return with(q >> 24, r.u32(e + 4));
        }
        return with(0, 0);
    }
    By item(uint32_t i) const {
        uint32_t c = count();
        if (type != 0xc0 || i >= c) return with(0, 0);
        return with(r.u8(v + 4 + (uint64_t)i), r.u32(v + 4 + ((uint64_t)c + 3 & ~3ull) + (uint64_t)i * 4));
    }
    float num() const { return type == 0xd2 ? bits(v) : type == 0xd1 ? (float)(int32_t)v : type == 0xd3 ? (float)v : 0; }
    static float bits(uint32_t x) { float f; memcpy(&f, &x, 4); return f; }
    mini::string text() const { return type == 0xa0 ? at_table(r.u32(8), v) : mini::string(); }
};

const char *const kLink3 = "Player", *const kHair3 = "Armor_1151_Head", *const kHand3 = "Link.Link_RaulSkin_RightHand";
// "Work/Component/ModelInfo/Armor_001_Head.engine__component__ModelInfo.gyml" -> "Armor_001_Head"
static mini::string stem(mini::string s) {
    size_t sl = s.rfind('/');
    if (sl != mini::string::npos) s = s.substr(sl + 1);
    size_t dot = s.find('.');
    if (dot != mini::string::npos) s.resize(dot);
    return s;
}
// The descriptions of one kind in an actor pack, the actor's own first: an upgraded piece has its first level's, and one can build
// on another ("$parent"), which then holds what it does not say itself.
struct Descr { mini::string file, parent; const unsigned char *p; size_t n; };
static mini::vector<Descr> descriptions(const Bytes &pack, const char *dir) {
    mini::vector<Descr> v, o;
    sarc_each(pack, [&](const mini::string &name, const unsigned char *p, size_t n) {
        if (!strncmp(name.c_str(), dir, strlen(dir))) v.push_back({stem(name), stem(By::open(p, n).key("$parent").text()), p, n});
    });
    for (size_t i = 0; i < v.size() && o.empty(); i++) {
        bool used = false;
        for (const Descr &k : v) used |= k.parent == v[i].file;
        if (!used) o.push_back(v[i]);
    }
    for (bool more = !o.empty(); more && o.size() < 8;) {
        more = false;
        mini::string want = o.back().parent;
        for (const Descr &k : v) if (!want.empty() && k.file == want) { o.push_back(k); more = true; break; }
    }
    return o;
}

static bool model_name(const Bytes &pack, mini::string *model) {
    mini::string project, name;
    for (const Descr &d : descriptions(pack, "Component/ModelInfo/")) {
        By y = By::open(d.p, d.n);
        if (project.empty()) project = y.key("ModelProjectName").text();
        if (name.empty()) name = y.key("FmdbName").text();
    }
    *model = project + "." + name;
    return !project.empty() && !name.empty();
}
// [UIT 0588] its colors when several share a model (Bokoblin: red, blue, black ...), and where its animations are
struct Variation { mini::string table; int frame = 0; };
static void variation(const Bytes &pack, mini::vector<Variation> *v, mini::vector<mini::string> *anims) {
    for (const Descr &d : descriptions(pack, "Component/ModelInfo/")) {
        By l = By::open(d.p, d.n).key("ModelVariationAnims");
        for (uint32_t i = 0; i < l.count() && i < 8 && l.type == 0xc0; i++) v->push_back({stem(l.item(i).key("Fmab").text()), (int)l.item(i).key("Frame").num()});
        if (!v->empty()) break;
    }
    for (const Descr &d : descriptions(pack, "Component/AnimationParam/")) {
        By l = By::open(d.p, d.n).key("AnimationResources");
        for (uint32_t i = l.type == 0xc0 ? l.count() : 0; i-- > 0;) anims->push_back(l.item(i).key("ModelProjectName").text());   // the last one is its own
        if (!anims->empty()) break;
    }
}
bool armor_model(GameFiles &g, const mini::string &id, mini::string *model) {
    Bytes b;
    bool ok = g.read_zs(("Pack/Actor/" + id + ".pack.zs").c_str(), &b) && model_name(b, model);
    b.free();
    return ok;
}
// what it covers, and the names its own materials can be covered by
static void covering(const Bytes &pack, Model3 *m) {
    bool a = false, b = false;
    for (const Descr &d : descriptions(pack, "Component/ArmorParam/")) {
        By y = By::open(d.p, d.n), l = y.key("HideMaterialGroupNameList"), h = y.key("HiddenMaterialGroupList");
        if (!a && l.type == 0xc0) { a = true; for (uint32_t i = 0; i < l.count() && i < 64; i++) m->covers.push_back(l.item(i).text()); }
        if (!b && h.type == 0xc0) {
            b = true;
            for (uint32_t i = 0; i < h.count() && i < 64; i++) {
                By e = h.item(i), names = e.key("MaterialNameList");
                for (uint32_t k = 0; k < names.count() && k < 64; k++)
                    for (Mat3 &x : m->mat) if (x.name == names.item(k).text()) x.groups.push_back(e.key("GroupName").text());
            }
        }
    }
}
void wear3(Model3 *const *m, int n) {
    for (int i = 0; i < n; i++)
        for (Mat3 &x : m[i]->mat) {
            x.hidden = x.albedo.empty();          // (the glass of goggles: nothing to see)
            for (int k = 0; k < n && !x.hidden; k++)
                if (k != i) for (const mini::string &c : m[k]->covers) for (const mini::string &g : x.groups) x.hidden |= c == g;
        }
}

// ---------------------------------------------------------------- textures
static void rgb565(uint32_t c, int *o) { o[0] = (c >> 11) * 255 / 31, o[1] = (c >> 5 & 63) * 255 / 63, o[2] = (c & 31) * 255 / 31; }
static void bc1(const unsigned char *b, unsigned char *o, bool alpha_mode) {   // 16 texels of RGBA; alpha_mode: BC1 itself (three colors and a hole)
    uint32_t c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8, ix = b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24;
    int c[4][4];
    rgb565(c0, c[0]), rgb565(c1, c[1]);
    c[0][3] = c[1][3] = c[2][3] = c[3][3] = 255;
    bool hole = alpha_mode && c0 <= c1;
    for (int k = 0; k < 3; k++) {
        c[2][k] = hole ? (c[0][k] + c[1][k]) / 2 : (2 * c[0][k] + c[1][k]) / 3;
        c[3][k] = hole ? 0 : (c[0][k] + 2 * c[1][k]) / 3;
    }
    if (hole) c[3][3] = 0;
    for (int i = 0; i < 16; i++) for (int k = 0; k < 4; k++) o[i * 4 + k] = (unsigned char)c[ix >> i * 2 & 3][k];
}
static void bc4(const unsigned char *b, unsigned char *o, int step, bool sgn) {   // one channel; signed: -1 .. 1 as 0 .. 255
    int a[8];
    if (sgn) a[0] = (signed char)b[0], a[1] = (signed char)b[1]; else a[0] = b[0], a[1] = b[1];
    if (a[0] > a[1]) for (int k = 1; k < 7; k++) a[k + 1] = ((7 - k) * a[0] + k * a[1]) / 7;
    else {
        for (int k = 1; k < 5; k++) a[k + 1] = ((5 - k) * a[0] + k * a[1]) / 5;
        a[6] = sgn ? -127 : 0, a[7] = sgn ? 127 : 255;
    }
    uint64_t ix = 0;
    for (int k = 0; k < 6; k++) ix |= (uint64_t)b[2 + k] << 8 * k;
    for (int i = 0; i < 16; i++) {
        int v = a[ix >> i * 3 & 7];
        o[i * step] = (unsigned char)(sgn ? (mini::max(v, -127) + 127) * 255 / 254 : v);
    }
}

bool txtg_read(const Bytes &b, Tex3 *t) {
    Rd r{b.p, b.n};
    t->free();
    if (b.n < 0x50 || memcmp(b.p + 4, "6PK0", 4)) return false;
    uint32_t head = r.u16(0), w = r.u16(8), h = r.u16(10), depth = r.u16(12), mips = r.u8(14), fmt = r.u16(0x3c), sel = r.u32(0x14), srgb_a = sel >> 24;
    if (!w || !h || w > 4096 || h > 4096 || !depth || !mips) return false;
    uint64_t count = (uint64_t)depth * mips, sizes = head + count * 4, at = sizes + count * 8;
    uint32_t sz = r.u32(sizes);
    if (r.bad || !r.has(at, sz) || !sz) return false;
    unsigned long long full = ZSTD_getFrameContentSize(b.p + at, sz);
    if (!full || full > 64u << 20) return false;      // (also the two error values)
    unsigned char *raw = (unsigned char *)SDL_malloc((size_t)full);
    if (!raw) return false;
    size_t n = ZSTD_decompress(raw, (size_t)full, b.p + at, sz);
    bool ok = !ZSTD_isError(n) && n == full;
    int kind = fmt >> 8, bw = 4, bh = 4, bpb = kind == 2 || kind == 3 || kind == 6 ? 8 : 16;
    auto log2h = [](uint32_t rows) { uint32_t v = rows + rows / 2; return v >= 128 ? 4u : v >= 64 ? 3u : v >= 32 ? 2u : v >= 16 ? 1u : 0u; };
    if (kind == 1) {   // ASTC of a footprint the header does not say: the one whose size it is
        static const unsigned char fp[][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
        bool found = false;
        for (auto &f : fp) {
            uint32_t bx = (w + f[0] - 1) / f[0], by = (h + f[1] - 1) / f[1], gx = (bx * 16 + 63) / 64, k = 1u << log2h(by);
            while (k > 1 && by <= k * 4) k /= 2;
            // the end of the last block: the size on the console, cut after its last row
            uint32_t y = by - 1, X = (bx - 1) * 16, xx = X % 64;
            uint64_t o = ((uint64_t)(y / (k * 8)) * gx * k + (X / 64) * k + (y % (k * 8)) / 8) * 512 + (xx / 32) * 256 + ((y % 8) / 2) * 64 + ((xx % 32) / 16) * 32 + (y % 2) * 16 + 16;
            if (o <= n && n - o < 512) { bw = f[0], bh = f[1], found = true; break; }
        }
        ok &= found;
    } else if (kind != 2 && kind != 3 && kind != 5 && kind != 6 && kind != 7) ok = false;
    uint32_t bx = (w + bw - 1) / bw, by = (h + bh - 1) / bh;
    unsigned char *lin = ok ? (unsigned char *)SDL_calloc((size_t)bx * by, bpb) : nullptr;
    size_t total = 0;
    int lv = 0;
    for (uint32_t x = w, y = h; lv < 14; lv++, x = mini::max(x / 2, 1u), y = mini::max(y / 2, 1u)) {
        t->off[lv] = total, total += (size_t)x * y * 4;
        if (x == 1 && y == 1) { lv++; break; }
    }
    t->px = lin ? (unsigned char *)SDL_malloc(total) : nullptr;
    ok = ok && t->px && deblock(raw, n, bx, by, bpb, log2h(by), lin);
    SDL_free(raw);
    if (!ok) { SDL_free(lin); t->free(); return false; }
    unsigned char *px = t->px;
    if (kind == 1) astc_decode_ldr(lin, w, h, bw, bh, true, px);
    else
        for (uint32_t y = 0; y < by; y++)
            for (uint32_t x = 0; x < bx; x++) {
                const unsigned char *s = lin + ((size_t)y * bx + x) * bpb;
                unsigned char o[64];
                if (kind == 2 || kind == 3) bc1(s, o, true);
                else if (kind == 5) bc1(s + 8, o, false), bc4(s, o + 3, 4, false);
                else {
                    for (int i = 0; i < 16; i++) o[i * 4 + 1] = o[i * 4 + 2] = 0, o[i * 4 + 3] = 255;
                    bool sg = fmt == 0x702 || fmt == 0x602;
                    bc4(s, o, 4, sg);
                    if (kind == 7) bc4(s + 8, o + 1, 4, sg); else for (int i = 0; i < 16; i++) o[i * 4 + 1] = o[i * 4 + 2] = o[i * 4];
                }
                for (int j = 0; j < 4 && y * 4 + j < h; j++)
                    memcpy(px + ((size_t)(y * 4 + j) * w + x * 4) * 4, o + j * 16, 4 * mini::min(4u, w - x * 4));
            }
    SDL_free(lin);
    t->w = (int)w, t->h = (int)h, t->levels = lv;
    if (srgb_a == 5) for (size_t i = 0; i < (size_t)w * h; i++) px[i * 4 + 3] = 255;   // the game reads its alpha as 1
    else if (kind != 6 && kind != 7) for (size_t i = 0; i < (size_t)w * h && !t->cutout; i++) t->cutout = px[i * 4 + 3] < 128;
    for (int l = 1; l < lv; l++) {
        int sw = mini::max((int)w >> (l - 1), 1), sh = mini::max((int)h >> (l - 1), 1), dw = mini::max(sw / 2, 1), dh = mini::max(sh / 2, 1);
        const unsigned char *s = px + t->off[l - 1];
        unsigned char *o = px + t->off[l];
        for (int y = 0; y < dh; y++) for (int x = 0; x < dw; x++) {
            int x0 = x * 2, y0 = y * 2, x1 = mini::min(x0 + 1, sw - 1), y1 = mini::min(y0 + 1, sh - 1);
            for (int k = 0; k < 4; k++)
                o[(y * dw + x) * 4 + k] = (unsigned char)((s[(y0 * sw + x0) * 4 + k] + s[(y0 * sw + x1) * 4 + k] + s[(y1 * sw + x0) * 4 + k] + s[(y1 * sw + x1) * 4 + k] + 2) / 4);
        }
    }
    return true;
}

// ---------------------------------------------------------------- the model
struct M34 { float m[3][4]; };
static M34 mul(const M34 &a, const M34 &b) {
    M34 r;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + (j == 3 ? a.m[i][3] : 0);
    return r;
}
static M34 trs(const float *s, const float *q, const float *t, bool euler) {
    float r[3][3];
    if (euler) {   // X, then Y, then Z
        float sx = sinf(q[0]), cx = cosf(q[0]), sy = sinf(q[1]), cy = cosf(q[1]), sz = sinf(q[2]), cz = cosf(q[2]);
        r[0][0] = cy * cz, r[0][1] = sx * sy * cz - cx * sz, r[0][2] = cx * sy * cz + sx * sz;
        r[1][0] = cy * sz, r[1][1] = sx * sy * sz + cx * cz, r[1][2] = cx * sy * sz - sx * cz;
        r[2][0] = -sy, r[2][1] = sx * cy, r[2][2] = cx * cy;
    } else {
        float x = q[0], y = q[1], z = q[2], w = q[3];
        r[0][0] = 1 - 2 * (y * y + z * z), r[0][1] = 2 * (x * y - z * w), r[0][2] = 2 * (x * z + y * w);
        r[1][0] = 2 * (x * y + z * w), r[1][1] = 1 - 2 * (x * x + z * z), r[1][2] = 2 * (y * z - x * w);
        r[2][0] = 2 * (x * z - y * w), r[2][1] = 2 * (y * z + x * w), r[2][2] = 1 - 2 * (x * x + y * y);
    }
    M34 o;
    for (int i = 0; i < 3; i++) { for (int j = 0; j < 3; j++) o.m[i][j] = r[i][j] * s[j]; o.m[i][3] = t[i]; }
    return o;
}
static M34 inverse(const M34 &a) {
    const float (*m)[4] = a.m;
    float c0 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c1 = m[1][2] * m[2][0] - m[1][0] * m[2][2], c2 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    float d = m[0][0] * c0 + m[0][1] * c1 + m[0][2] * c2;
    d = fabsf(d) > 1e-20f ? 1 / d : 0;
    M34 r;
    r.m[0][0] = c0 * d, r.m[1][0] = c1 * d, r.m[2][0] = c2 * d;
    r.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * d, r.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * d, r.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * d;
    r.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * d, r.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * d, r.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * d;
    for (int i = 0; i < 3; i++) r.m[i][3] = -(r.m[i][0] * m[0][3] + r.m[i][1] * m[1][3] + r.m[i][2] * m[2][3]);
    return r;
}
static void norm3(float *v) { float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-12f) v[0] /= l, v[1] /= l, v[2] /= l; }

bool bfres_read(const Bytes &b, Model3 *m, mini::string *why) {
    Rd r{b.p, b.n};
    auto fail = [&](const char *t) { *why = t; m->mesh.clear(), m->mat.clear(); return false; };
    if (b.n < 0x100 || memcmp(b.p, "FRES    ", 8) || r.u8(0xa) != 10) return fail("not a model of this version of the game");
    uint64_t md = r.u64(0x28);
    if (!r.has(md, 0x78) || memcmp(b.p + md, "FMDL", 4)) return fail("no model in the file");
    uint64_t skl = r.u64(md + 0x18), shapes = r.u64(md + 0x28), mats = r.u64(md + 0x38);
    uint32_t nshape = r.u16(md + 0x6a), nmat = r.u16(md + 0x6c);
    uint64_t base = r.u32(((uint64_t)r.u32(0x1c) + 7) & ~7ull);      // where uit-meshcodec put the triangles
    if (r.bad || nshape > 512 || nmat > 512 || !base) return fail("no triangles in the file");
    mini::vector<M34> rest;
    uint64_t bones = r.u64(skl + 0x10), m2b = r.u64(skl + 0x18);
    uint32_t nbone = r.u16(skl + 0x38), nm2b = r.u16(skl + 0x3a) + r.u16(skl + 0x3c);
    if (!r.has(bones, (uint64_t)nbone * 0x58)) return fail("no bones in the file");
    for (uint32_t i = 0; i < nbone; i++) {
        uint64_t o = bones + i * 0x58ull;
        Bone3 t;
        t.name = r.str(r.u64(o)), t.euler = (r.u32(o + 0x2c) >> 12 & 7) == 1;
        for (int k = 0; k < 3; k++) t.s[k] = r.f32(o + 0x30 + k * 4), t.t[k] = r.f32(o + 0x4c + k * 4);
        for (int k = 0; k < 4; k++) t.r[k] = r.f32(o + 0x3c + k * 4);
        uint32_t p = r.u16(o + 0x22);
        t.parent = p < i ? (int)p : -1;
        M34 l = trs(t.s, t.r, t.t, t.euler);
        rest.push_back(t.parent >= 0 ? mul(rest[p], l) : l);
        M34 u = inverse(rest[i]);
        memcpy(t.undo, u.m, sizeof t.undo);
        m->bone.push_back(t);
    }
    for (uint32_t i = 0; i < nmat; i++) {
        uint64_t o = mats + i * 0xb0ull;
        if (!r.has(o, 0xb0) || memcmp(b.p + o, "FMAT", 4)) return fail("a material is damaged");
        Mat3 t;
        t.name = r.str(r.u64(o + 8));
        t.skin = strstr(t.name.c_str(), "Skin") || t.name == "Mt_Face" || t.name == "Mt_Head";
        uint64_t names = r.u64(o + 0x20), info = r.u64(o + 0x30), dict = r.u64(o + 0x38);
        uint32_t nt = r.u8(o + 0xa2), ns = dict ? r.u32(dict + 4) : 0;
        for (uint32_t k = 0; k < ns && k < nt && k < 32; k++) {
            mini::string s = r.str(r.u64(dict + 8 + 16 * (k + 1ull) + 8)), n = r.str(r.u64(names + k * 8ull));
            if (s == "_a0") { t.albedo = n; for (int a = 0; a < 2; a++) t.wrap[a] = (unsigned char)r.u8(info + k * 0x20ull + a); }
            else if (s == "_n0") t.normal = n;
            else if (s == "_s0") t.spec = n;
            else if (s == "_ao0") t.ao = n;
        }
        uint64_t ud = r.u64(o + 0x70), us = ud ? r.u64(ud + 8) : 0;
        if (ud && r.str(r.u64(ud)) == "HideMaterialGroup") for (uint32_t k = 0, c = r.u32(ud + 0x10); k < c && k < 32; k++) t.groups.push_back(r.str(r.u64(us + k * 8ull)));
        m->mat.push_back(t);
    }
    bool first = true;
    for (uint32_t i = 0; i < nshape; i++) {
        uint64_t f = shapes + i * 0x60ull;
        if (!r.has(f, 0x60) || memcmp(b.p + f, "FSHP", 4)) return fail("a part is damaged");
        uint64_t vt = r.u64(f + 0x10), me = r.u64(f + 0x18);
        uint32_t mat = r.u16(f + 0x52), sb = r.u16(f + 0x54), skin = r.u8(f + 0x5a);
        if (!r.has(vt, 0x58) || memcmp(b.p + vt, "FVTX", 4) || mat >= nmat) return fail("a part is damaged");
        uint64_t attr = r.u64(vt + 8), sizes = r.u64(vt + 0x30), strides = r.u64(vt + 0x38);
        uint32_t na = r.u8(vt + 0x4c), nb = r.u8(vt + 0x4d), count = r.u32(vt + 0x50);
        uint64_t buf[16], at = base + r.u32(vt + 0x48);
        uint32_t stride[16];
        if (nb > 16 || na > 32 || count > 1u << 20) return fail("a part is damaged");
        for (uint32_t k = 0; k < nb; k++) buf[k] = at, stride[k] = r.u32(strides + k * 16ull), at = (at + r.u32(sizes + k * 16ull) + 7) & ~7ull;
        struct At { uint32_t fmt = 0, off = 0, b = 0; bool on = false; } A[8];   // position, normal, tangent, uv, bones, weights, more bones, more weights
        static const char *const nm[8] = {"_p0", "_n0", "_t0", "_u0", "_i0", "_w0", "_i1", "_w1"};
        for (uint32_t k = 0; k < na; k++) {
            mini::string s = r.str(r.u64(attr + k * 16ull));
            for (int j = 0; j < 8; j++)
                if (s == nm[j]) A[j].fmt = r.u32(attr + k * 16ull + 8) & 0xffff, A[j].off = r.u16(attr + k * 16ull + 12), A[j].b = r.u16(attr + k * 16ull + 14), A[j].on = A[j].b < nb;
        }
        if (r.bad || !A[0].on) return fail("a part is damaged");
        for (int j = 0; j < 8; j++) if (A[j].on && count && !r.has(buf[A[j].b] + (count - 1ull) * stride[A[j].b] + A[j].off, 1)) return fail("a part is damaged");
        Mesh3 g;
        g.name = r.str(r.u64(f + 8)), g.mat = (int)mat;
        g.rest.reserve(count), g.hold.reserve(count);
        auto snorm = [](uint32_t v, int bits) { int s = (int)(v << (32 - bits)) >> (32 - bits); float x = s / (float)((1 << (bits - 1)) - 1); return x < -1 ? -1.0f : x; };
        for (uint32_t k = 0; k < count; k++) {
            Vert3 v = {};
            auto o = [&](int j) { return buf[A[j].b] + (uint64_t)k * stride[A[j].b] + A[j].off; };
            for (int c = 0; c < 3; c++) v.p[c] = A[0].fmt == 0x1805 ? r.f32(o(0) + c * 4) : half(r.u16(o(0) + c * 2));
            if (A[1].on) { uint32_t n = r.u32(o(1)); for (int c = 0; c < 3; c++) v.n[c] = snorm(n >> 10 * c, 10); }
            if (A[2].on) for (int c = 0; c < 4; c++) v.t[c] = snorm(r.u8(o(2) + c), 8);
            if (A[3].on) for (int c = 0; c < 2; c++) {
                uint64_t q = o(3);
                v.u[c] = A[3].fmt == 0x1205 ? half(r.u16(q + c * 2)) : A[3].fmt == 0x1202 ? snorm(r.u16(q + c * 2), 16) : A[3].fmt == 0x901 ? r.u8(q + c) / 255.0f : r.u16(q + c * 2) / 65535.0f;
            }
            Hold3 hd = {};
            if (skin <= 1) {   // hung on one bone: its numbers are the bone's
                uint32_t bi = sb;
                if (skin == 1 && A[4].on) { uint32_t x = r.u8(o(4)); bi = x < nm2b ? r.u16(m2b + x * 2ull) : 0xffff; }
                if (bi < rest.size()) {
                    const M34 &w = rest[bi];
                    Vert3 s = v;
                    for (int a = 0; a < 3; a++) {
                        v.p[a] = w.m[a][0] * s.p[0] + w.m[a][1] * s.p[1] + w.m[a][2] * s.p[2] + w.m[a][3];
                        v.n[a] = w.m[a][0] * s.n[0] + w.m[a][1] * s.n[1] + w.m[a][2] * s.n[2];
                        v.t[a] = w.m[a][0] * s.t[0] + w.m[a][1] * s.t[1] + w.m[a][2] * s.t[2];
                    }
                    hd.bone[0] = (uint16_t)bi, hd.w[0] = 1;
                }
            } else {           // held by several: the four that hold it most
                float sum = 0;
                for (uint32_t c = 0; c < skin && c < 8; c++) {
                    int j = c < 4 ? 4 : 6;
                    if (!A[j].on || !A[j + 1].on) break;
                    uint32_t x = r.u8(o(j) + (c & 3)), bi = x < nm2b ? r.u16(m2b + x * 2ull) : 0xffff;
                    float wt = r.u8(o(j + 1) + (c & 3)) / 255.0f;
                    if (bi >= rest.size()) continue;
                    int low = 0;
                    for (int q = 1; q < 4; q++) if (hd.w[q] < hd.w[low]) low = q;
                    if (wt > hd.w[low]) hd.bone[low] = (uint16_t)bi, hd.w[low] = wt;
                }
                for (float q : hd.w) sum += q;
                if (sum > 0) for (float &q : hd.w) q /= sum;
            }
            norm3(v.n), norm3(v.t);
            g.rest.push_back(v), g.hold.push_back(hd);
        }
        uint32_t fo = r.u32(me + 0x20), prim = r.u32(me + 0x24), it = r.u32(me + 0x28), ic = r.u32(me + 0x2c), fv = r.u32(me + 0x30);
        if (r.bad || prim != 3 || it > 2 || ic > 1u << 22 || !r.has(base + fo, (uint64_t)ic << it)) return fail("a part is damaged");
        g.i.reserve(ic);
        for (uint32_t k = 0; k + 2 < ic; k += 3) {
            uint32_t t[3];
            bool in = true;
            for (int c = 0; c < 3; c++) {
                uint64_t q = base + fo + ((uint64_t)(k + c) << it);
                t[c] = (it == 0 ? r.u8(q) : it == 1 ? r.u16(q) : r.u32(q)) + fv;
                in &= t[c] < count;
            }
            if (in && t[0] != t[1] && t[1] != t[2] && t[0] != t[2]) for (int c = 0; c < 3; c++) g.i.push_back(t[c]);
        }
        first &= g.i.empty();
        m->mesh.push_back(mini::move(g));
    }
    if (first) return fail("nothing to show in the file");
    m->pose(Pose3());
    m->bounds();
    return true;
}

// ---------------------------------------------------------------- [UIT 0584] the animations
bool anim_read(const Bytes &b, const char *name, Anim3 *out) {
    Rd r{b.p, b.n};
    if (b.n < 0x140 || memcmp(b.p, "FRES", 4)) return false;
    for (uint64_t o = 0xf0; o + 0x50 <= b.n && !memcmp(b.p + o, "FSKA", 4); o += 0x50) {
        if (r.str(r.u64(o + 8)) != name) continue;
        Anim3 a;
        a.name = name, a.frames = (float)r.u32(o + 0x40);
        uint64_t bones = r.u64(o + 0x28);
        uint32_t nb = r.u16(o + 0x4c);
        if ((r.u32(o + 4) >> 12 & 7) != 1 || nb > 512 || a.frames < 1) return false;   // (the turns as three angles: all of Link's are)
        for (uint32_t i = 0; i < nb; i++) {
            uint64_t q = bones + i * 0x38ull, base = r.u64(q + 0x10), cur = r.u64(q + 8);
            uint32_t fl = r.u32(q + 0x28), nc = r.u8(q + 0x2e);
            Track3 t;
            t.bone = r.str(r.u64(q));
            for (int k = 0; k < 3; k++) {   // sizes 3, turns 4, places 3, those that are there
                if (!(fl >> (3 + k) & 1)) continue;
                t.has[k] = true;
                for (int c = 0; c < 3; c++) t.base[k * 3 + c] = r.f32(base + c * 4);
                base += k == 1 ? 16 : 12;
            }
            for (uint32_t k = 0; k < nc && k < 10; k++) {
                uint64_t c = cur + k * 0x30ull, fr = r.u64(c), ky = r.u64(c + 8);
                uint32_t f = r.u16(c + 0x10), n = r.u16(c + 0x12), to = r.u32(c + 0x14), ft = f & 3, kt = f >> 2 & 3, ct = f >> 4 & 7;
                float scale = r.f32(c + 0x20), off = r.f32(c + 0x24);
                Curve3 v;
                v.at = to >= 4 && to < 16 ? (int)(to - 4) / 4 : to >= 0x20 && to < 0x2c ? 3 + (int)(to - 0x20) / 4 : to >= 0x10 && to < 0x1c ? 6 + (int)(to - 0x10) / 4 : -1;
                v.n = ct == 0 ? 4 : ct == 1 ? 2 : 1;
                if (v.at < 0 || ct > 2 || !n || n > 4096) continue;
                for (uint32_t j = 0; j < n; j++) {
                    v.t.push_back(ft == 0 ? r.f32(fr + j * 4) : ft == 1 ? (int16_t)r.u16(fr + j * 2) / 32.0f : (float)r.u8(fr + j));
                    for (int e = 0; e < v.n; e++) {
                        uint64_t w = (uint64_t)j * v.n + e;
                        float x = kt == 0 ? r.f32(ky + w * 4) : kt == 1 ? (float)(int16_t)r.u16(ky + w * 2) : (float)(signed char)r.u8(ky + w);
                        v.c.push_back(x * scale + (e ? 0 : off));
                    }
                }
                t.has[v.at / 3] = true;
                t.curve.push_back(mini::move(v));
            }
            a.track.push_back(mini::move(t));
            if (r.bad) return false;
        }
        *out = mini::move(a);
        return true;
    }
    return false;
}

void anim_names(const Bytes &b, mini::vector<AnimName3> *out) {
    Rd r{b.p, b.n};
    if (b.n < 0x140 || memcmp(b.p, "FRES", 4)) return;
    for (uint64_t o = 0xf0; o + 0x50 <= b.n && !memcmp(b.p + o, "FSKA", 4); o += 0x50) {
        AnimName3 a;
        a.name = r.str(r.u64(o + 8)), a.frames = (int)r.u32(o + 0x40);
        if (!a.name.empty()) out->push_back(a);
    }
}

static void track_at(const Track3 &t, float f, float *v) {
    memcpy(v, t.base, 9 * sizeof(float));
    for (const Curve3 &c : t.curve) {
        size_t n = c.t.size(), k = 0;
        while (k + 1 < n && c.t[k + 1] <= f) k++;
        const float *q = &c.c[k * c.n];
        float d = k + 1 < n ? c.t[k + 1] - c.t[k] : 0, x = d > 0 ? mini::clamp((f - c.t[k]) / d, 0.0f, 1.0f) : 0;
        v[c.at] = c.n == 4 ? q[0] + x * (q[1] + x * (q[2] + x * q[3])) : c.n == 2 ? q[0] + x * q[1] : k + 1 < n ? q[0] + x * (q[1] - q[0]) : q[0];
    }
}
static void quat(const float *e, float *q) {   // from the three angles, X then Y then Z
    float cx = cosf(e[0] / 2), sx = sinf(e[0] / 2), cy = cosf(e[1] / 2), sy = sinf(e[1] / 2), cz = cosf(e[2] / 2), sz = sinf(e[2] / 2);
    q[0] = sx * cy * cz - cx * sy * sz, q[1] = cx * sy * cz + sx * cy * sz, q[2] = cx * cy * sz - sx * sy * cz, q[3] = cx * cy * cz + sx * sy * sz;
}

void Model3::pose(const Pose3 &p) {
    moved++;
    mini::vector<M34> w, move;
    w.reserve(bone.size()), move.reserve(bone.size());
    auto find = [](const Anim3 *a, const mini::string &n) { if (a) for (const Track3 &t : a->track) if (t.bone == n) return &t; return (const Track3 *)nullptr; };
    for (const Bone3 &b : bone) {
        float s[3], q[4], t[3];
        memcpy(s, b.s, sizeof s), memcpy(t, b.t, sizeof t);
        if (b.euler) quat(b.r, q); else memcpy(q, b.r, sizeof q);
        const Anim3 *an[2] = {p.a, p.mix > 0 ? p.b : nullptr};
        float at[2] = {p.ta, p.tb}, rs[3], rq[4], rt[3];
        memcpy(rs, s, sizeof s), memcpy(rq, q, sizeof q), memcpy(rt, t, sizeof t);
        for (int k = 0; k < 2; k++) {
            if (!an[k]) continue;
            float s2[3], q2[4], t2[3], v[9];
            memcpy(s2, rs, sizeof s), memcpy(q2, rq, sizeof q), memcpy(t2, rt, sizeof t);
            if (const Track3 *x = find(an[k], b.name)) {
                track_at(*x, at[k], v);
                if (x->has[0]) memcpy(s2, v, sizeof s2);
                if (x->has[1]) quat(v + 3, q2);
                if (x->has[2] && (b.parent >= 0 || !(b.name == "Root"))) memcpy(t2, v + 6, sizeof t2);   // [UIT 0588] (Root is how far he gets: he stays here)
            }
            float m = k ? p.mix : 1, dot = q[0] * q2[0] + q[1] * q2[1] + q[2] * q2[2] + q[3] * q2[3], sg = dot < 0 ? -1.0f : 1.0f, l = 0;
            for (int c = 0; c < 3; c++) s[c] += (s2[c] - s[c]) * m, t[c] += (t2[c] - t[c]) * m;
            for (int c = 0; c < 4; c++) q[c] += (q2[c] * sg - q[c]) * m, l += q[c] * q[c];
            l = l > 1e-12f ? 1 / sqrtf(l) : 0;
            for (float &c : q) c *= l;
        }
        M34 l = trs(s, q, t, false), o = b.parent >= 0 ? mul(w[b.parent], l) : l;
        if (!p.a) {   // the models stand with their arms straight out: down to the sides, a little forward, the elbows not stiff
            float side = b.name == "Arm_1_L" ? -1.0f : b.name == "Arm_1_R" ? 1.0f : 0, zero[3] = {}, one[3] = {1, 1, 1}, turn[3] = {};
            if (side) turn[0] = -0.10f, turn[2] = side * 1.08f;
            else if (b.name == "Arm_2_L" || b.name == "Arm_2_R") turn[0] = -0.30f, turn[2] = b.name[6] == 'L' ? -0.08f : 0.08f;
            if (turn[0] != 0 || turn[2] != 0) {   // about the joint, in the room
                float j[3] = {o.m[0][3], o.m[1][3], o.m[2][3]};
                for (int a = 0; a < 3; a++) o.m[a][3] = 0;
                o = mul(trs(one, turn, zero, true), o);
                for (int a = 0; a < 3; a++) o.m[a][3] = j[a];
            }
        }
        w.push_back(o);
        M34 u;
        memcpy(u.m, b.undo, sizeof u.m);
        move.push_back(mul(o, u));                     // from where a vertex is in the file to where it goes
    }
    for (Mesh3 &g : mesh) {
        g.v.resize(g.rest.size());
        for (size_t i = 0; i < g.rest.size(); i++) {
            const Vert3 &s = g.rest[i];
            const Hold3 &h = g.hold[i];
            Vert3 &v = g.v[i];
            v = s;
            float m[3][4] = {};
            bool any = false;
            for (int k = 0; k < 4; k++) {
                if (h.w[k] <= 0 || h.bone[k] >= move.size()) continue;
                const M34 &b = move[h.bone[k]];
                any = true;
                for (int a = 0; a < 3; a++) for (int c = 0; c < 4; c++) m[a][c] += b.m[a][c] * h.w[k];
            }
            if (!any) continue;
            for (int a = 0; a < 3; a++) {
                v.p[a] = m[a][0] * s.p[0] + m[a][1] * s.p[1] + m[a][2] * s.p[2] + m[a][3];
                v.n[a] = m[a][0] * s.n[0] + m[a][1] * s.n[1] + m[a][2] * s.n[2];
                v.t[a] = m[a][0] * s.t[0] + m[a][1] * s.t[1] + m[a][2] * s.t[2];
            }
        }
    }
}

void Model3::stand_up(bool bow) {
    pose(Pose3());
    for (Mesh3 &g : mesh) {
        for (Vert3 &v : g.v)
            for (float *q : {v.p, v.n, v.t}) {
                float x = q[0], y = q[1], z = q[2];
                if (bow) q[0] = z, q[1] = x, q[2] = y; else q[1] = z, q[2] = -y;
            }
        g.rest = g.v;
        for (Hold3 &h : g.hold) h = Hold3();
    }
    anim_from.clear();
}

void Model3::bounds() {
    bool first = true;
    for (const Mesh3 &g : mesh)
        for (uint32_t x : g.i) {
            const float *p = g.v[x].p;
            for (int c = 0; c < 3; c++) {
                if (first || p[c] < lo[c]) lo[c] = p[c];
                if (first || p[c] > hi[c]) hi[c] = p[c];
            }
            first = false;
        }
}

void Model3::free() {
    for (Tex3 &t : tex) t.free();
    tex.clear(), texname.clear(), mesh.clear(), mat.clear(), covers.clear(), bone.clear(), anim_from.clear();
    actor.clear(), dye = -1;
}

int Model3::texture(GameFiles &g, const mini::string &name) {
    if (name.empty()) return -1;
    for (size_t i = 0; i < texname.size(); i++) if (texname[i] == name) return tex[i].px ? (int)i : -1;
    Bytes b;
    Tex3 t;
    if (g.read(("TexToGo/" + name + ".txtg").c_str(), &b)) txtg_read(b, &t);
    b.free();
    texname.push_back(name), tex.push_back(t);
    return t.px ? (int)tex.size() - 1 : -1;
}

// An animation that swaps textures has for each material and texture slot a curve that steps through a list of names.
// fn(material, slot, the names of the frames from .. from + count - 1)
template <class F> static bool tex_anim(const Bytes &b, const char *table, int from, int count, F fn) {
    Rd r{b.p, b.n};
    if (b.n < 0x100 || memcmp(b.p, "FRES    ", 8)) return false;
    for (uint64_t o = 0xf0; o + 0x70 <= b.n && !memcmp(b.p + o, "FMAA", 4); o += 0x70) {
        if (r.str(r.u64(o + 8)) != table) continue;
        uint64_t mats = r.u64(o + 0x28), names = r.u64(o + 0x38);
        uint32_t nm = r.u16(o + 0x62), nt = r.u16(o + 0x6c);
        for (uint32_t i = 0; i < nm && i < 64; i++) {
            uint64_t q = mats + i * 0x40ull, pat = r.u64(q + 0x10), cur = r.u64(q + 0x18);
            mini::string name = r.str(r.u64(q));
            uint32_t np = r.u16(q + 0x34), nc = r.u16(q + 0x38);
            for (uint32_t k = 0; k < np && k < 16; k++) {
                uint32_t ci = r.u16(pat + k * 0x10ull + 8);
                if (ci >= nc) continue;
                uint64_t c = cur + ci * 0x30ull, fr = r.u64(c), ky = r.u64(c + 8);
                uint32_t fl = r.u16(c + 0x10), keys = r.u16(c + 0x12), ft = fl & 3, kt = fl >> 2 & 3;
                int base = (int)r.u32(c + 0x24);
                mini::vector<mini::string> d;
                for (int f = from; f < from + count; f++) {   // the last step at or before this frame
                    int at = -1;
                    for (uint32_t j = 0; j < keys && j < 64; j++) {
                        float t = ft == 0 ? r.f32(fr + j * 4) : ft == 1 ? (int16_t)r.u16(fr + j * 2) / 32.0f : r.u8(fr + j);
                        if (t <= f + 0.01f || !j) at = (int)j;
                    }
                    if (at < 0) break;
                    int v = base + (kt == 0 ? (int)r.u32(ky + at * 4) : kt == 1 ? (int16_t)r.u16(ky + at * 2) : (signed char)r.u8(ky + at));
                    if (v < 0 || v >= (int)nt) break;
                    d.push_back(r.str(r.u64(names + v * 8ull)));
                }
                if ((int)d.size() == count && !r.bad) fn(name, r.str(r.u64(pat + k * 0x10ull)), d);
            }
        }
        return !r.bad;
    }
    return false;
}
// A dye is a frame of one.
bool dyes_read(const Bytes &b, const char *table, Model3 *m) {
    return tex_anim(b, table, 0, 16, [&](const mini::string &mat, const mini::string &slot, const mini::vector<mini::string> &d) {
        if (slot == "_a0") for (Mat3 &x : m->mat) if (x.name == mat) x.dyes = d;
    });
}

void Model3::set_dye(GameFiles &g, int d) {
    dye = d;
    for (Mat3 &m : mat) {
        m.ta = d > 0 && d < (int)m.dyes.size() ? texture(g, m.dyes[d]) : -1;
        if (m.ta < 0) m.ta = texture(g, m.albedo);
    }
}

bool Model3::load(GameFiles &g, const mini::string &id, int d, const Unpack3 &unpack, mini::string *why) {
    free();
    mini::string model;
    Bytes mc, b, pack;
    bool file = id.find('.') != mini::string::npos;   // a model by its file name, worn by nobody
    if (file) model = id;
    bool ok = (file || (g.read_zs(("Pack/Actor/" + id + ".pack.zs").c_str(), &pack) && model_name(pack, &model))) && g.read(("Model/" + model + ".bfres.mc").c_str(), &mc);
    if (!ok) *why = "the game files have no model for it";
    else if (!unpack(mc, &b)) ok = false, *why = "its model could not be unpacked";
    mc.free();
    mini::vector<Variation> var;
    if (ok && !file) variation(pack, &var, &anim_from);
    ok = ok && bfres_read(b, this, why);
    b.free();
    if (ok && !file) covering(pack, this);
    pack.free();
    if (ok && id == kHand3)   // the arm in three lengths: a piece says how much of it shows (the hand, up to the elbow, all of it)
        for (Mat3 &m : mat) {
            const char *n = m.name.c_str(), l = m.name.empty() ? 0 : m.name[m.name.size() - 1];
            if (strstr(n, "_Ring_") || strstr(n, "Monyou_Ornaments")) { m.albedo.clear(); continue; }   // the sages' rings
            m.groups.push_back("G_Upper_RaulHand_All_Hide");
            if (strstr(n, "RaulSkin")) m.tint = 0.34f;      // the game darkens the arm in its shader: about that much
            if (strstr(n, "Mt_Upper_") && (l == 'B' || l == 'C')) m.groups.push_back("G_Upper_RaulHand_A");
            if (strstr(n, "Mt_Upper_") && l == 'C') m.groups.push_back("G_Upper_RaulHand_B");
        }
    if (!ok) { free(); return false; }
    actor = id;
    if (!file && g.read_zs(("Model/" + model.substr(0, model.find('.')) + ".anim.bfres.zs").c_str(), &b)) {
        for (const Variation &v : var)
            tex_anim(b, v.table.c_str(), v.frame, 1, [&](const mini::string &mat_, const mini::string &slot, const mini::vector<mini::string> &t) {
                for (Mat3 &x : mat) if (x.name == mat_) { if (slot == "_a0") x.albedo = t[0]; else if (slot == "_n0") x.normal = t[0]; else if (slot == "_s0") x.spec = t[0]; }
            });
        if (id.rfind("Armor_", 0) == 0) dyes_read(b, strstr(id.c_str(), "_Head") ? "Head_ftp" : strstr(id.c_str(), "_Upper") ? "Upper_ftp" : "Lower_ftp", this);
    }
    b.free();
    for (Mat3 &m : mat) m.tn = texture(g, m.normal), m.ts = texture(g, m.spec), m.to = texture(g, m.ao);
    set_dye(g, d);
    // [UIT 0588] rock and jelly are painted by the game's shaders, not by a texture: nothing (or a mask in loud colors) would be seen
    bool seen = false;
    for (const Mat3 &m : mat) seen |= m.ta >= 0;
    if (!seen || id.rfind("Enemy_Chuchu_", 0) == 0) { free(); *why = "it has no texture of its own"; return false; }
    return true;
}

// ---------------------------------------------------------------- [UIT 0589] a build of Autobuild
// "CmbAct", two zeros, a version, how many parts, how many joints; then 21 places of 280 bytes: where it is (3 x 4), two more of
// those, how large, the actor's name; then the joints.
bool cai_parts(const unsigned char *b, size_t n, mini::vector<Part3> *out) {
    out->clear();
    if (n < kCaiSize || memcmp(b, "CmbAct", 6)) return false;
    Rd r{b, n};
    uint32_t c = b[9];
    if (!c || c > kCaiParts) return false;
    for (uint32_t i = 0; i < c; i++) {
        uint64_t o = 12 + i * 280ull;
        Part3 p;
        for (int k = 0; k < 12; k++) {
            p.m[k] = r.f32(o + k * 4);
            if (!(p.m[k] > -1000 && p.m[k] < 1000)) return false;
        }
        const char *t = (const char *)b + o + 0x98;
        size_t l = 0;
        while (l < 64 && t[l]) {   // a name of a file: letters, digits and _
            if (!((t[l] >= 'a' && t[l] <= 'z') || (t[l] >= 'A' && t[l] <= 'Z') || (t[l] >= '0' && t[l] <= '9') || t[l] == '_')) return false;
            l++;
        }
        if (!l || l == 64) return false;
        p.actor = mini::string(t, l);
        out->push_back(p);
    }
    return true;
}

bool Model3::load_build(GameFiles &g, const unsigned char *cai, size_t n, const Unpack3 &unpack, mini::string *why) {
    free();
    mini::vector<Part3> part;
    if (!cai_parts(cai, n, &part)) { *why = "this is not a build"; return false; }
    for (size_t i = 0; i < part.size(); i++) {
        bool seen = false;
        for (size_t k = 0; k < i; k++) seen |= part[k].actor == part[i].actor;
        if (seen) continue;
        Model3 one;
        mini::string w;
        if (!one.load(g, part[i].actor, 0, unpack, &w)) { *why = part[i].actor + ": " + w; continue; }   // (the others can still be seen)
        int t0 = (int)tex.size(), m0 = (int)mat.size();
        for (size_t k = 0; k < one.tex.size(); k++) tex.push_back(one.tex[k]), texname.push_back(one.texname[k]);
        one.tex.clear();                       // (they are this model's now)
        for (Mat3 &m : one.mat) {
            for (int *t : {&m.ta, &m.tn, &m.ts, &m.to}) if (*t >= 0) *t += t0;
            m.dyes.clear(), m.hidden = false;
            mat.push_back(mini::move(m));
        }
        for (size_t k = i; k < part.size(); k++) {
            if (!(part[k].actor == part[i].actor)) continue;
            const float *a = part[k].m;
            for (const Mesh3 &s : one.mesh) {
                Mesh3 d;
                d.name = s.name, d.mat = s.mat + m0, d.i = s.i;
                d.rest.reserve(s.v.size()), d.hold.resize(s.v.size());
                for (const Vert3 &v : s.v) {
                    Vert3 q = v;
                    for (int x = 0; x < 3; x++) {
                        q.p[x] = a[x * 4] * v.p[0] + a[x * 4 + 1] * v.p[1] + a[x * 4 + 2] * v.p[2] + a[x * 4 + 3];
                        q.n[x] = a[x * 4] * v.n[0] + a[x * 4 + 1] * v.n[1] + a[x * 4 + 2] * v.n[2];
                        q.t[x] = a[x * 4] * v.t[0] + a[x * 4 + 1] * v.t[1] + a[x * 4 + 2] * v.t[2];
                    }
                    d.rest.push_back(q);
                }
                d.v = d.rest;
                mesh.push_back(mini::move(d));
            }
        }
    }
    if (mesh.empty()) { free(); return false; }
    actor = "build", dye = 0;
    bounds();
    return true;
}

// ---------------------------------------------------------------- drawing
struct Tri { float x[3], y[3], z[3], iw[3]; int y0, y1; const Vert3 *v[3]; const Model3 *m; int mat; float lod; };
struct Job {
    const mini::vector<Tri> *tri;
    int w, h, y0, y1;
    float *depth;
    int *id;
    unsigned char *out;
    const float *rot;              // model -> camera, 3 x 3
};
static float g_lin[256];
static unsigned char g_srgb[4097];
static void tables() {
    static bool done = false;
    if (done) return;
    for (int i = 0; i < 256; i++) { float c = i / 255.0f; g_lin[i] = c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
    for (int i = 0; i <= 4096; i++) { float c = i / 4096.0f; c = c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - 0.055f; g_srgb[i] = (unsigned char)(c * 255 + 0.5f); }
    done = true;
}
static int wrapi(int x, int n, int mode) {
    if (mode == 2) return x < 0 ? 0 : x >= n ? n - 1 : x;
    if (mode == 1) { int p = n * 2; x %= p; if (x < 0) x += p; return x < n ? x : p - 1 - x; }
    x %= n;
    return x < 0 ? x + n : x;
}
static void sample(const Tex3 &t, float u, float v, float lod, const unsigned char *wrap, bool color, float *o) {   // color: to linear light
    int l = mini::clamp((int)(lod + 0.5f), 0, t.levels - 1), w = mini::max(t.w >> l, 1), h = mini::max(t.h >> l, 1);
    float x = u * w - 0.5f, y = v * h - 0.5f;
    if (!(x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f)) x = y = 0;
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - xi, fy = y - yi;
    int x0 = wrapi(xi, w, wrap[0]), x1 = wrapi(xi + 1, w, wrap[0]), y0 = wrapi(yi, h, wrap[1]), y1 = wrapi(yi + 1, h, wrap[1]);
    const unsigned char *p = t.px + t.off[l], *a = p + ((size_t)y0 * w + x0) * 4, *b = p + ((size_t)y0 * w + x1) * 4, *c = p + ((size_t)y1 * w + x0) * 4, *d = p + ((size_t)y1 * w + x1) * 4;
    float wa = (1 - fx) * (1 - fy), wb = fx * (1 - fy), wc = (1 - fx) * fy, wd = fx * fy;
    for (int k = 0; k < 4; k++)
        o[k] = color && k < 3 ? g_lin[a[k]] * wa + g_lin[b[k]] * wb + g_lin[c[k]] * wc + g_lin[d[k]] * wd : (a[k] * wa + b[k] * wb + c[k] * wc + d[k] * wd) * (1 / 255.0f);
}
static bool bary(const Tri &t, float px, float py, float *l) {   // perspective-correct shares of the three corners
    float a = (t.x[1] - px) * (t.y[2] - py) - (t.x[2] - px) * (t.y[1] - py), b = (t.x[2] - px) * (t.y[0] - py) - (t.x[0] - px) * (t.y[2] - py),
          c = (t.x[0] - px) * (t.y[1] - py) - (t.x[1] - px) * (t.y[0] - py), s = a + b + c;
    if (s == 0) return false;
    a *= t.iw[0] / s, b *= t.iw[1] / s, c *= t.iw[2] / s;
    s = a + b + c;
    l[0] = a / s, l[1] = b / s, l[2] = c / s;
    return true;
}
static float smooth(float a, float b, float x) { x = mini::clamp((x - a) / (b - a), 0.0f, 1.0f); return x * x * (3 - 2 * x); }

static void draw_rows(const Job &j) {
    const mini::vector<Tri> &T = *j.tri;
    for (size_t k = 0; k < T.size(); k++) {   // what is in front, everywhere
        const Tri &t = T[k];
        int y0 = mini::max(t.y0, j.y0), y1 = mini::min(t.y1, j.y1);
        if (y0 >= y1) continue;
        float e = (t.x[1] - t.x[0]) * (t.y[2] - t.y[0]) - (t.x[2] - t.x[0]) * (t.y[1] - t.y[0]);
        float ie = 1 / e;
        float minx = mini::min(mini::min(t.x[0], t.x[1]), t.x[2]), maxx = mini::max(mini::max(t.x[0], t.x[1]), t.x[2]);
        int x0 = mini::max((int)ceilf(minx - 0.5f), 0), x1 = mini::min((int)floorf(maxx - 0.5f) + 1, j.w);
        if (x0 >= x1) continue;
        const Mat3 &m = t.m->mat[t.mat];
        const Tex3 *cut = m.ta >= 0 && t.m->tex[m.ta].cutout ? &t.m->tex[m.ta] : nullptr;
        float dax = -(t.y[2] - t.y[1]) * ie, dbx = -(t.y[0] - t.y[2]) * ie;
        float day = (t.x[2] - t.x[1]) * ie, dby = (t.x[0] - t.x[2]) * ie;
        float px = x0 + 0.5f, py = y0 + 0.5f;
        float a0 = ((t.x[1] - px) * (t.y[2] - py) - (t.x[2] - px) * (t.y[1] - py)) * ie, b0 = ((t.x[2] - px) * (t.y[0] - py) - (t.x[0] - px) * (t.y[2] - py)) * ie;
        for (int y = y0; y < y1; y++, a0 += day, b0 += dby) {
            float a = a0, b = b0;
            float *dp = j.depth + (size_t)y * j.w;
            int *ip = j.id + (size_t)y * j.w;
            for (int x = x0; x < x1; x++, a += dax, b += dbx) {
                float c = 1 - a - b;
                if (a < -1e-5f || b < -1e-5f || c < -1e-5f) continue;
                float z = a * t.z[0] + b * t.z[1] + c * t.z[2];   // (1 / distance: straight on the screen)
                if (z <= dp[x]) continue;
                if (cut) {
                    float l[3], q[4];
                    if (!bary(t, x + 0.5f, y + 0.5f, l)) continue;
                    sample(*cut, l[0] * t.v[0]->u[0] + l[1] * t.v[1]->u[0] + l[2] * t.v[2]->u[0], l[0] * t.v[0]->u[1] + l[1] * t.v[1]->u[1] + l[2] * t.v[2]->u[1], mini::max(t.lod - 1, 0.0f), m.wrap, false, q);
                    if (q[3] < 0.5f) continue;
                }
                dp[x] = z, ip[x] = (int)k;
            }
        }
    }
    static const float L[3] = {-0.42f, 0.62f, 0.66f};   // the light: over the left shoulder of the viewer, turning with nothing
    for (int y = j.y0; y < j.y1; y++) {
        const int *ip = j.id + (size_t)y * j.w;
        unsigned char *o = j.out + (size_t)y * j.w * 4;
        for (int x = 0; x < j.w; x++, o += 4) {
            if (ip[x] < 0) { o[0] = o[1] = o[2] = o[3] = 0; continue; }
            const Tri &t = T[ip[x]];
            const Mat3 &m = t.m->mat[t.mat];
            float l[3] = {1, 0, 0}, uv[2], n[3], tg[4], al[4] = {0.5f, 0.5f, 0.5f, 1}, sp = 0, ao = 1;
            bary(t, x + 0.5f, y + 0.5f, l);
            for (int k = 0; k < 2; k++) uv[k] = l[0] * t.v[0]->u[k] + l[1] * t.v[1]->u[k] + l[2] * t.v[2]->u[k];
            for (int k = 0; k < 3; k++) n[k] = l[0] * t.v[0]->n[k] + l[1] * t.v[1]->n[k] + l[2] * t.v[2]->n[k];
            for (int k = 0; k < 4; k++) tg[k] = l[0] * t.v[0]->t[k] + l[1] * t.v[1]->t[k] + l[2] * t.v[2]->t[k];
            if (m.ta >= 0) sample(t.m->tex[m.ta], uv[0], uv[1], t.lod, m.wrap, true, al);
            for (int k = 0; k < 3; k++) al[k] *= m.tint;
            float q[4];
            if (m.ts >= 0) { sample(t.m->tex[m.ts], uv[0], uv[1], t.lod, m.wrap, false, q); sp = q[0]; }
            if (m.to >= 0) { sample(t.m->tex[m.to], uv[0], uv[1], t.lod, m.wrap, false, q); ao = 0.5f + 0.5f * q[0]; }
            norm3(n);
            if (m.tn >= 0) {
                sample(t.m->tex[m.tn], uv[0], uv[1], t.lod, m.wrap, false, q);
                float nx = q[0] * 2 - 1.0039f, ny = q[1] * 2 - 1.0039f, nz2 = 1 - nx * nx - ny * ny, nz = nz2 > 0 ? sqrtf(nz2) : 0;
                float s = tg[3] < 0 ? -1.0f : 1.0f, bt[3] = {(n[1] * tg[2] - n[2] * tg[1]) * s, (n[2] * tg[0] - n[0] * tg[2]) * s, (n[0] * tg[1] - n[1] * tg[0]) * s};
                for (int k = 0; k < 3; k++) n[k] = tg[k] * nx + bt[k] * ny + n[k] * nz;
            }
            float c[3];
            for (int k = 0; k < 3; k++) c[k] = j.rot[k * 3] * n[0] + j.rot[k * 3 + 1] * n[1] + j.rot[k * 3 + 2] * n[2];
            norm3(c);
            if (c[2] < 0 && (t.x[1] - t.x[0]) * (t.y[2] - t.y[0]) - (t.x[2] - t.x[0]) * (t.y[1] - t.y[0]) > 0) for (float &k : c) k = -k;   // the inside of cloth
            float d = c[0] * L[0] + c[1] * L[1] + c[2] * L[2];
            float lit = smooth(-0.06f, 0.22f, d) * ao, up = 0.5f + 0.5f * c[1];
            float rim = 1 - mini::max(c[2], 0.0f);
            rim = rim * rim * rim * (0.25f + 0.75f * lit) * 0.32f;
            float hx = L[0], hy = L[1], hz = L[2] + 1, hl = 1 / sqrtf(hx * hx + hy * hy + hz * hz), hd = mini::max((c[0] * hx + c[1] * hy + c[2] * hz) * hl, 0.0f);
            float gl = m.skin ? 0 : sp * smooth(0.93f, 0.995f, hd) * lit * 0.16f;
            static const float key[3] = {1.52f, 1.46f, 1.34f}, sky[3] = {0.80f, 0.86f, 0.97f}, ground[3] = {0.52f, 0.49f, 0.48f};
            for (int k = 0; k < 3; k++) {
                float amb = ground[k] + (sky[k] - ground[k]) * up, v = al[k] * (amb * ao + key[k] * lit) + (al[k] * 0.6f + 0.05f) * rim + gl * (0.35f + 0.65f * al[k]) * key[k];
                o[k] = g_srgb[(int)(mini::clamp(v, 0.0f, 1.0f) * 4096)];
            }
            o[3] = 255;
        }
    }
}

bool camera3(const Model3 *const *m, int n, const View3 &vw, int w, int h, Cam3 *c) {
    float lo[3], hi[3];
    bool any = false;
    for (int i = 0; i < n; i++) {
        if (!m[i] || m[i]->mesh.empty()) continue;
        for (int k = 0; k < 3; k++) lo[k] = any ? mini::min(lo[k], m[i]->lo[k]) : m[i]->lo[k], hi[k] = any ? mini::max(hi[k], m[i]->hi[k]) : m[i]->hi[k];
        any = true;
    }
    if (!any || w < 1 || h < 1) return false;
    float cy = cosf(vw.yaw), sy = sinf(vw.yaw), cp = cosf(vw.pitch), sp = sinf(vw.pitch);
    float R[9] = {cy, 0, -sy, -sp * sy, cp, -sp * cy, cp * sy, sp, cp * cy};
    memcpy(c->R, R, sizeof R);
    float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    for (int k = 0; k < 3; k++) c->mid[k] = (lo[k] + hi[k]) / 2;
    c->mid[1] += dy * 0.5f * vw.height;
    // it fits from every side: as wide as its corner to corner, seen from five times its size
    float wide = sqrtf(dx * dx + dz * dz);
    c->rad = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz), c->dist = c->rad * 5 + 0.01f;
    c->fit = mini::min(w / (wide * 1.12f), h / (sqrtf(dy * dy + dz * dz * 0.10f) * 1.09f)) * c->dist * vw.zoom;
    return true;
}

bool floor3(const Model3 *const *m, int n, const View3 &vw, int w, int h, int k, float *xy) {
    Cam3 c;
    if (!camera3(m, n, vw, w, h, &c)) return false;
    float lo = 0, hi = 0;
    bool any = false;
    for (int i = 0; i < n; i++) {
        if (!m[i] || m[i]->mesh.empty()) continue;
        lo = any ? mini::min(lo, m[i]->lo[1]) : m[i]->lo[1], hi = any ? mini::max(hi, m[i]->hi[1]) : m[i]->hi[1], any = true;
    }
    float r = (hi - lo) * 0.33f;
    for (int j = 0; j < 2; j++, r *= 0.76f)
        for (int i = 0; i < k; i++) {
            float a = 6.2831853f * i / k, p[3] = {r * cosf(a), lo - c.mid[1], r * sinf(a)};
            float x = c.R[0] * p[0] + c.R[1] * p[1] + c.R[2] * p[2], y = c.R[3] * p[0] + c.R[4] * p[1] + c.R[5] * p[2];
            float iz = 1 / mini::max(c.dist - (c.R[6] * p[0] + c.R[7] * p[1] + c.R[8] * p[2]), c.rad * 0.05f);
            *xy++ = w * 0.5f + x * c.fit * iz, *xy++ = h * 0.5f - y * c.fit * iz;
        }
    return true;
}

void render3(const Model3 *const *m, int n, const View3 &vw, int W, int H, bool fine, unsigned char *rgba) {
    memset(rgba, 0, (size_t)W * H * 4);
    tables();
    int ss = fine ? 2 : 1, w = W * ss, h = H * ss;
    Cam3 cam;
    if (!camera3(m, n, vw, w, h, &cam)) return;
    const float *R = cam.R, *mid = cam.mid;
    float dist = cam.dist, rad = cam.rad, fit = cam.fit;
    mini::vector<Tri> tri;
    size_t total = 0;
    for (int i = 0; i < n; i++) if (m[i]) for (const Mesh3 &g : m[i]->mesh) total += g.i.size() / 3;
    tri.reserve(total);
    mini::vector<float> sv;
    for (int i = 0; i < n; i++) {
        if (!m[i]) continue;
        for (const Mesh3 &g : m[i]->mesh) {
            if (m[i]->mat[g.mat].hidden) continue;
            sv.resize(g.v.size() * 3);
            for (size_t k = 0; k < g.v.size(); k++) {
                float p[3] = {g.v[k].p[0] - mid[0], g.v[k].p[1] - mid[1], g.v[k].p[2] - mid[2]};
                float x = R[0] * p[0] + R[1] * p[1] + R[2] * p[2], y = R[3] * p[0] + R[4] * p[1] + R[5] * p[2], z = dist - (R[6] * p[0] + R[7] * p[1] + R[8] * p[2]);
                float iz = 1 / mini::max(z, rad * 0.05f);
                sv[k * 3] = w * 0.5f + x * fit * iz, sv[k * 3 + 1] = h * 0.5f - y * fit * iz, sv[k * 3 + 2] = iz;
            }
            const Mat3 &mt = m[i]->mat[g.mat];
            for (size_t k = 0; k + 2 < g.i.size(); k += 3) {
                Tri t;
                float my = 1e9f, My = -1e9f;
                for (int c = 0; c < 3; c++) {
                    const float *s = &sv[g.i[k + c] * 3];
                    t.x[c] = s[0], t.y[c] = s[1], t.z[c] = t.iw[c] = s[2], t.v[c] = &g.v[g.i[k + c]];
                    my = mini::min(my, s[1]), My = mini::max(My, s[1]);
                }
                t.y0 = mini::max((int)ceilf(my - 0.5f), 0), t.y1 = mini::min((int)floorf(My - 0.5f) + 1, h);
                float area = fabsf((t.x[1] - t.x[0]) * (t.y[2] - t.y[0]) - (t.x[2] - t.x[0]) * (t.y[1] - t.y[0]));
                if (t.y0 >= t.y1 || area < 1e-6f) continue;
                t.m = m[i], t.mat = g.mat, t.lod = 0;
                if (mt.ta >= 0) {
                    const Tex3 &x = m[i]->tex[mt.ta];
                    const float *a = t.v[0]->u, *b = t.v[1]->u, *c = t.v[2]->u;
                    float ua = fabsf((b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])) * x.w * x.h;
                    if (ua > area) t.lod = 0.5f * log2f(ua / area);
                }
                tri.push_back(t);
            }
        }
    }
    size_t px = (size_t)w * h;
    float *depth = (float *)SDL_calloc(px, sizeof(float));
    int *id = (int *)SDL_malloc(px * sizeof(int));
    unsigned char *big = ss == 1 ? rgba : (unsigned char *)SDL_malloc(px * 4);
    if (depth && id && big) {
        memset(id, 0xff, px * sizeof(int));
        int nt = mini::clamp(vw.threads, 1, 16);
        // small bands, handed out as they are asked for: the model is seldom spread evenly
        struct Pool { Job base; int bands, h; SDL_AtomicInt next; } pool;
        pool.base = {&tri, w, h, 0, 0, depth, id, big, R};
        pool.bands = nt == 1 ? 1 : nt * 4, pool.h = h;
        SDL_SetAtomicInt(&pool.next, 0);
        auto run = [](void *u) -> int {
            Pool &p = *(Pool *)u;
            for (int b; (b = SDL_AddAtomicInt(&p.next, 1)) < p.bands;) {
                Job j = p.base;
                j.y0 = p.h * b / p.bands, j.y1 = p.h * (b + 1) / p.bands;
                draw_rows(j);
            }
            return 0;
        };
        SDL_Thread *th[16];
        SDL_ThreadFunction fn = run;
        for (int i = 1; i < nt; i++) th[i] = SDL_CreateThread(fn, "armor", &pool);
        run(&pool);
        for (int i = 1; i < nt; i++) if (th[i]) SDL_WaitThread(th[i], nullptr);
        if (ss == 2)
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {   // four samples: colors weighted by what is there, so the edge has no dark line
                    const unsigned char *a = big + ((size_t)y * 2 * w + x * 2) * 4, *q[4] = {a, a + 4, a + (size_t)w * 4, a + (size_t)w * 4 + 4};
                    int s[3] = {}, c = 0;
                    for (auto *e : q) if (e[3]) { c++; for (int k = 0; k < 3; k++) s[k] += e[k]; }
                    unsigned char *o = rgba + ((size_t)y * W + x) * 4;
                    for (int k = 0; k < 3; k++) o[k] = c ? (unsigned char)(s[k] / c) : 0;
                    o[3] = (unsigned char)(c * 255 / 4);
                }
    }
    SDL_free(depth), SDL_free(id);
    if (big != rgba) SDL_free(big);
}

}  // namespace ut
