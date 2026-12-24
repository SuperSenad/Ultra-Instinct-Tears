// [UIT 0581] see gamepics.h. The formats: zstd frames, some with a dictionary from Pack/ZsDic.pack.zs (a SARC archive); BNTX, one
// block-linear texture. Every offset read from a file is checked against its size: a damaged file is a picture that is not there.
#include "gamepics.h"
#include "jpeg.h"
#include <string.h>
#include <zstd.h>
extern "C" {
#include "../src/gfx/tex/astc.h"
}

namespace ut {

static uint16_t r16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t r32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t r64(const unsigned char *p) { return r32(p) | (uint64_t)r32(p + 4) << 32; }
static constexpr size_t kMaxFile = 64u << 20;

bool GameFiles::open(const mini::string &r) {
    close();
    root = r;
    if (root.empty()) return false;
    size_t n = 0;
    idx.p = (unsigned char *)SDL_LoadFile((root + "/runtime-index.bin").c_str(), &n);
    idx.n = n;
    if (idx.p) {
        count = idx.n >= 24 && !memcmp(idx.p, "TOTKRFS1", 8) ? r64(idx.p + 8) : 0;
        strs = count ? r64(idx.p + 16) : 0;
        if (count && count <= (idx.n - 24) / 24 && strs <= idx.n && idx.p[idx.n - 1] == 0) bin = SDL_IOFromFile((root + "/romfs.bin").c_str(), "rb");
        packed = bin != nullptr;
        if (packed) return true;
        idx.free();
    }
    SDL_PathInfo pi;
    return SDL_GetPathInfo((root + "/Pack/ZsDic.pack.zs").c_str(), &pi) && pi.type == SDL_PATHTYPE_FILE;
}

void GameFiles::close() {
    if (bin) SDL_CloseIO(bin);
    bin = nullptr;
    idx.free(), dic.free();
    count = strs = 0, packed = dic_tried = false;
}

bool GameFiles::find(const char *path, uint64_t *off, uint64_t *size) const {
    uint64_t lo = 0, hi = count;   // the paths are in byte order
    while (lo < hi) {
        uint64_t m = (lo + hi) / 2;
        const unsigned char *e = idx.p + 24 + m * 24;
        uint64_t at = strs + r32(e + 16);
        if (at >= idx.n) return false;
        int c = strcmp((const char *)idx.p + at, path);   // (the file ends in a 0: open())
        if (!c) { *off = r64(e), *size = r64(e + 8); return true; }
        if (c < 0) lo = m + 1; else hi = m;
    }
    return false;
}

bool GameFiles::has(const char *path) const {
    uint64_t o, s;
    if (packed) return find(path, &o, &s);
    SDL_PathInfo pi;
    return SDL_GetPathInfo((root + "/" + path).c_str(), &pi) && pi.type == SDL_PATHTYPE_FILE;
}

bool GameFiles::read(const char *path, Bytes *out) {
    out->free();
    if (!packed) {
        size_t n = 0;
        out->p = (unsigned char *)SDL_LoadFile((root + "/" + path).c_str(), &n);
        out->n = n;
        return out->p != nullptr;
    }
    uint64_t off, size;
    if (!find(path, &off, &size) || !size || size > kMaxFile) return false;
    if (SDL_SeekIO(bin, (Sint64)off, SDL_IO_SEEK_SET) < 0) return false;
    out->p = (unsigned char *)SDL_malloc((size_t)size);
    if (!out->p) return false;
    out->n = (size_t)size;
    if (SDL_ReadIO(bin, out->p, out->n) != out->n) { out->free(); return false; }
    return true;
}

// the file of a SARC archive whose data begins with a zstd dictionary of this id
static bool sarc_dict(const Bytes &b, unsigned id, const unsigned char **p, size_t *n) {
    if (b.n < 0x20 || memcmp(b.p, "SARC", 4)) return false;
    size_t data = r32(b.p + 12), files = r16(b.p + 0x1a);
    if (data > b.n || 0x20 + files * 16 > b.n) return false;
    for (size_t i = 0; i < files; i++) {
        const unsigned char *e = b.p + 0x20 + i * 16;
        size_t s = r32(e + 8), t = r32(e + 12);
        if (s > t || t > b.n - data) continue;
        if (ZSTD_getDictID_fromDict(b.p + data + s, t - s) == id) { *p = b.p + data + s, *n = t - s; return true; }
    }
    return false;
}

bool GameFiles::unzs(const Bytes &in, Bytes *out) {
    unsigned long long size = ZSTD_getFrameContentSize(in.p, in.n);
    if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN || !size || size > kMaxFile) return false;
    unsigned id = ZSTD_getDictID_fromFrame(in.p, in.n);
    const unsigned char *d = nullptr;
    size_t dn = 0;
    if (id && !sarc_dict(dic, id, &d, &dn)) return false;
    ZSTD_DCtx *c = ZSTD_createDCtx();
    out->p = (unsigned char *)SDL_malloc((size_t)size);
    out->n = (size_t)size;
    size_t got = c && out->p ? ZSTD_decompress_usingDict(c, out->p, out->n, in.p, in.n, d, dn) : 0;
    ZSTD_freeDCtx(c);
    if (ZSTD_isError(got) || got != out->n) { out->free(); return false; }
    return true;
}

bool GameFiles::read_zs(const char *path, Bytes *out) {
    Bytes z;
    out->free();
    if (!dic_tried) {   // the archive of dictionaries needs none itself
        dic_tried = true;
        Bytes p;
        if (read("Pack/ZsDic.pack.zs", &p)) unzs(p, &dic);
        p.free();
    }
    bool ok = read(path, &z) && unzs(z, out);
    z.free();
    return ok;
}

bool deblock(const unsigned char *src, size_t n, unsigned bx, unsigned by, unsigned bpb, unsigned layout, unsigned char *out) {
    unsigned gx = (bx * bpb + 63) / 64, bh = 1u << layout;       // GOBs (64 bytes x 8 rows) across
    while (bh > 1 && by <= bh * 4) bh /= 2;                      // lower than half a block of GOBs: a smaller one
    for (unsigned y = 0; y < by; y++)
        for (unsigned x = 0; x < bx; x++) {
            unsigned X = x * bpb, xx = X % 64;
            uint64_t gob = (uint64_t)(y / (bh * 8)) * gx * bh + (X / 64) * bh + (y % (bh * 8)) / 8;
            uint64_t o = gob * 512 + (xx / 32) * 256 + ((y % 8) / 2) * 64 + ((xx % 32) / 16) * 32 + (y % 2) * 16 + xx % 16;
            if (o + bpb > n) return false;
            memcpy(out + ((size_t)y * bx + x) * bpb, src + o, bpb);
        }
    return true;
}

bool bntx_rgba(const unsigned char *b, size_t n, int *pw, int *ph, unsigned char **rgba) {
    if (n < 0x40 || memcmp(b, "BNTX", 4)) return false;
    size_t t = 0;
    for (size_t i = 0; i + 0x2a0 < n && !t; i += 8) if (!memcmp(b + i, "BRTI", 4)) t = i;
    if (!t) return false;
    uint32_t fmt = r32(b + t + 0x1c), w = r32(b + t + 0x24), h = r32(b + t + 0x28), layout = r32(b + t + 0x34);
    // the item pictures are ASTC 4x4, [UIT 0587] the tiles of the map 12x12 (the large ones) and 8x8
    unsigned bs = (fmt >> 8) == 0x2d ? 4 : (fmt >> 8) == 0x34 ? 8 : (fmt >> 8) == 0x3a ? 12 : 0;
    if (!bs || !w || !h || w > 4096 || h > 4096 || layout > 5) return false;
    // the address of the first mip: a pointer to a list of offsets from the start of the file
    uint64_t list = r64(b + t + 0x70);
    if (list + 8 > n) return false;
    uint64_t at = r64(b + list);
    uint32_t bx = (w + bs - 1) / bs, by = (h + bs - 1) / bs;
    if (at >= n) return false;
    unsigned char *lin = (unsigned char *)SDL_calloc((size_t)bx * by, 16), *px = (unsigned char *)SDL_malloc((size_t)w * h * 4);
    bool ok = lin && px && deblock(b + at, n - at, bx, by, 16, layout, lin);
    if (ok) astc_decode_ldr(lin, w, h, bs, bs, (fmt & 0xff) == 6, px);
    SDL_free(lin);
    if (!ok) { SDL_free(px); return false; }
    *pw = (int)w, *ph = (int)h, *rgba = px;
    return true;
}

// ---------------------------------------------------------------- the pictures

// [UIT 0586] the photo of a save: caption.sav says at the variable 0x63696a32 where it is: its size, then a JPEG
static bool caption_photo(const char *file, int *w, int *h, unsigned char **px) {
    size_t n = 0;
    unsigned char *b = (unsigned char *)SDL_LoadFile(file, &n);
    for (size_t i = 0x28; b && i + 8 <= n && i < 0x400; i += 8) {
        if (r32(b + i) != 0x63696a32u) continue;
        size_t at = r32(b + i + 4), size = at + 4 <= n ? r32(b + at) : 0;
        if (size && size <= n - at - 4) *px = jpeg_rgba(b + at + 4, size, w, h);
        break;
    }
    SDL_free(b);
    return *px != nullptr;
}
// [UIT 0587] a tile of the map. There is one picture for every mix of what a player has uncovered on it (F, T): the one with all of it.
static bool map_tile(GameFiles &f, const mini::string &name, Bytes *b) {
    mini::string base = "UI/Map/MainField/" + name.substr(0, 10);
    if (f.read_zs((base + ".bntx.zs").c_str(), b)) return true;      // (the Depths have only one)
    for (const char *more : {"", "_A_A", "_A"})   // (where there is an _A_A, _A is without its clouds)
        for (const char *t : {"_T", "_TT", "_TTT", "_TTTT"}) {
            mini::string p = base + t + more + ".bntx.zs";
            if (f.has(p.c_str()) && f.read_zs(p.c_str(), b)) return true;
        }
    return false;
}

int SDLCALL GamePics::worker(void *self) {
    GamePics &g = *(GamePics *)self;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    GameFiles f;
    bool have = f.open(g.root);
    SDL_LockMutex(g.mu);
    if (!have) g.off = true;
    while (!g.quit) {
        if (g.todo.empty()) { SDL_WaitCondition(g.cv, g.mu); continue; }
        Pic *p = g.todo.back();   // the newest wish: what is on the screen now
        g.todo.pop_back();
        const mini::string name = p->name;
        g.busy = 1;
        SDL_UnlockMutex(g.mu);
        Bytes b;
        int w = 0, h = 0;
        unsigned char *px = nullptr;
        if (name.rfind("photo:", 0) == 0) caption_photo(name.c_str() + 6 + strcspn(name.c_str() + 6, "|") + 1, &w, &h, &px);
        else if (have && (name.rfind("map:", 0) == 0 ? map_tile(f, name.substr(4), &b)
                          : f.read_zs((name.rfind("book:", 0) == 0 ? "UI/Tex/PictureBook/" + name.substr(5) + "_Icon.bntx.zs" : "UI/Tex/Icon/" + name + ".bntx.zs").c_str(), &b))) bntx_rgba(b.p, b.n, &w, &h, &px);
        b.free();
        if (px && name.rfind("map:", 0) == 0 && name.back() == 'h') {   // half its size: the largest tiles are 36 MB as they come
            for (int y = 0; y < h / 2; y++) for (int x = 0; x < w / 2; x++) for (int c = 0; c < 4; c++) {
                const unsigned char *q = px + ((size_t)y * 2 * w + x * 2) * 4 + c;
                px[((size_t)y * (w / 2) + x) * 4 + c] = (unsigned char)((q[0] + q[4] + q[(size_t)w * 4] + q[(size_t)w * 4 + 4] + 2) / 4);
            }
            w /= 2, h /= 2;
            if (void *n = SDL_realloc(px, (size_t)w * h * 4)) px = (unsigned char *)n;
        }
        SDL_LockMutex(g.mu);
        g.busy = 0;
        p->px = px, p->w = w, p->h = h;
        if (!px) p->st = Missing;
    }
    SDL_UnlockMutex(g.mu);
    return 0;
}

void GamePics::start(const mini::string &romfs) {
    if (started) return;
    started = true;
    root = romfs;
    off = root.empty();
    mu = SDL_CreateMutex(), cv = SDL_CreateCondition();
    th = SDL_CreateThread(worker, "game pictures", this);
    if (!th) off = true;
}

GamePics::Pic *GamePics::find(const mini::string &name) {
    for (Pic *p : pics) if (p->name == name) return p;
    return nullptr;
}

SDL_Texture *GamePics::get(SDL_Renderer *ren, const mini::string &name, State *st, double now, double *since) {
    (void)ren;
    State dummy;
    if (!st) st = &dummy;
    *st = Off;
    if (!started || !th || name.empty()) return nullptr;
    SDL_LockMutex(mu);
    if (off && name.rfind("photo:", 0) != 0) { SDL_UnlockMutex(mu); return nullptr; }
    Pic *p = find(name);
    if (!p) {
        void *mem = SDL_malloc(sizeof(Pic));
        if (!mem) { SDL_UnlockMutex(mu); return nullptr; }
        p = new (mini_place{}, mem) Pic;
        p->name = name;
        pics.push_back(p);
        todo.push_back(p);
        SDL_SignalCondition(cv);
    }
    p->used = now;
    *st = p->st;
    if (since) *since = p->since;
    SDL_Texture *t = p->tex;
    SDL_UnlockMutex(mu);
    return t;
}

void GamePics::frame(SDL_Renderer *ren, double now) {
    if (!th) return;
    SDL_LockMutex(mu);
    int made = 0;
    for (Pic *p : pics) {
        if (!p->px || made >= 8) continue;
        if (p->w > 1000) made += 7;        // (a large tile of the map: one a frame)
        SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, p->w, p->h);
        if (t) {
            SDL_UpdateTexture(t, nullptr, p->px, p->w * 4);
            SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
        }
        SDL_free(p->px);
        p->px = nullptr, p->tex = t, p->st = t ? Ready : Missing, p->since = now;
        made++;
    }
    size_t bytes = 0;
    for (Pic *p : pics) if (p->tex) bytes += (size_t)p->w * p->h * 4;
    // 100 MB of item pictures, [UIT 0587] or 320 MB with the map: those not shown for two seconds go (they are read again when needed)
    if (pics.size() > 400 || bytes > 320u << 20) {
        size_t k = 0;
        for (size_t i = 0; i < pics.size(); i++) {
            Pic *p = pics[i];
            if (p->tex && now - p->used > 2) { SDL_DestroyTexture(p->tex); p->~Pic(); SDL_free(p); }
            else pics[k++] = p;
        }
        pics.resize(k);
    }
    SDL_UnlockMutex(mu);
}

bool GamePics::settled() {
    if (!th) return true;
    SDL_LockMutex(mu);
    bool s = todo.empty() && !busy;
    for (Pic *p : pics) s = s && !p->px;
    SDL_UnlockMutex(mu);
    return s;
}

void GamePics::stop() {
    if (th) {
        SDL_LockMutex(mu);
        quit = true;
        SDL_SignalCondition(cv);
        SDL_UnlockMutex(mu);
        SDL_WaitThread(th, nullptr);
        th = nullptr;
    }
    for (Pic *p : pics) { if (p->tex) SDL_DestroyTexture(p->tex); SDL_free(p->px); p->~Pic(); SDL_free(p); }
    pics.clear(), todo.clear();
    if (cv) SDL_DestroyCondition(cv);
    if (mu) SDL_DestroyMutex(mu);
    cv = nullptr, mu = nullptr;
}

}  // namespace ut
