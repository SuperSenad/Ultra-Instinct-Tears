// [UIT 0586] see gametext.h. MSBT ("MsgStdBn"): sections of 16-byte headers; LBL1 has the labels in buckets, each with the number of
// its text; TXT2 has the texts in UTF-16, with codes for colors and pictures (0x0e, a group, a kind, a length, and 0x0f to close).
#include "gametext.h"
#include <string.h>

namespace ut {

static uint32_t t16(const unsigned char *p) { return p[0] | p[1] << 8; }
static uint32_t t32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static mini::string utf8(const unsigned char *p, size_t n) {
    mini::string s;
    for (size_t i = 0; i + 2 <= n;) {
        uint32_t c = t16(p + i);
        i += 2;
        if (!c) break;
        if (c == 0x0e) { if (i + 6 > n) break; i += 6 + t16(p + i + 4); continue; }
        if (c == 0x0f) { i += 4; continue; }
        if (c == '\n' || c == '\r') c = ' ';
        if (c >= 0xd800 && c < 0xdc00 && i + 2 <= n) { uint32_t l = t16(p + i); if (l >= 0xdc00 && l < 0xe000) c = 0x10000 + ((c - 0xd800) << 10) + (l - 0xdc00), i += 2; }
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) s += (char)(0xc0 | c >> 6), s += (char)(0x80 | (c & 63));
        else if (c < 0x10000) s += (char)(0xe0 | c >> 12), s += (char)(0x80 | (c >> 6 & 63)), s += (char)(0x80 | (c & 63));
        else s += (char)(0xf0 | c >> 18), s += (char)(0x80 | (c >> 12 & 63)), s += (char)(0x80 | (c >> 6 & 63)), s += (char)(0x80 | (c & 63));
    }
    return s;
}

bool msbt_read(const unsigned char *b, size_t n, const mini::function<void(const mini::string &, const mini::string &)> &fn) {
    if (n < 0x20 || memcmp(b, "MsgStdBn", 8) || t16(b + 8) != 0xfeff || b[0xc] != 1) return false;   // UTF-16, this byte order
    const unsigned char *lbl = nullptr, *txt = nullptr;
    size_t ln = 0, tn = 0, o = 0x20;
    for (uint32_t k = t16(b + 0xe); k-- && o + 16 <= n;) {
        size_t s = t32(b + o + 4);
        if (s > n - o - 16) return false;
        if (!memcmp(b + o, "LBL1", 4)) lbl = b + o + 16, ln = s;
        if (!memcmp(b + o, "TXT2", 4)) txt = b + o + 16, tn = s;
        o = (o + 16 + s + 15) & ~(size_t)15;
    }
    if (!lbl || !txt || ln < 4 || tn < 4) return false;
    uint32_t count = t32(txt), groups = t32(lbl);
    if (count > (tn - 4) / 4 || groups > (ln - 4) / 8) return false;
    for (uint32_t g = 0; g < groups; g++) {
        uint32_t c = t32(lbl + 4 + g * 8ull);
        size_t p = t32(lbl + 8 + g * 8ull);
        while (c--) {
            if (p >= ln) return false;
            size_t l = lbl[p];
            if (l + 5 > ln - p) return false;
            uint32_t i = t32(lbl + p + 1 + l);
            if (i < count) {
                size_t at = t32(txt + 4 + i * 4ull), end = i + 1 < count ? t32(txt + 8 + i * 4ull) : tn;
                if (at <= end && end <= tn) fn(mini::string((const char *)lbl + p + 1, l), utf8(txt + at, end - at));
            }
            p += l + 5;
        }
    }
    return true;
}

// one file of a SARC archive
static bool in_sarc(const Bytes &b, const char *name, const unsigned char **p, size_t *n) {
    if (b.n < 0x20 || memcmp(b.p, "SARC", 4)) return false;
    size_t data = t32(b.p + 12), files = t16(b.p + 0x1a), names = 0x20 + files * 16 + 8, len = strlen(name);
    if (data > b.n || names > b.n) return false;
    for (size_t i = 0; i < files; i++) {
        const unsigned char *e = b.p + 0x20 + i * 16;
        size_t at = names + (size_t)(t32(e + 4) & 0xffffff) * 4, s = t32(e + 8), t = t32(e + 12);
        if (at >= b.n || len >= b.n - at || memcmp(b.p + at, name, len + 1) || s > t || t > b.n - data) continue;
        *p = b.p + data + s, *n = t - s;
        return true;
    }
    return false;
}

template <class T> static void sort_id(mini::vector<T> &v) {
    if (v.size() > 1) qsort(v.data(), v.size(), sizeof(T), [](const void *a, const void *b) { return strcmp(((const T *)a)->id.c_str(), ((const T *)b)->id.c_str()); });
}

int SDLCALL GameText::worker(void *self) {
    GameText &t = *(GameText *)self;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    GameFiles g;
    Bytes b;
    if (g.open(t.root))
        for (int v = 143; v >= 100 && !b.p; v--) {        // (the number is that of the version that last changed a text)
            char p[64];
            SDL_snprintf(p, sizeof p, "Mals/USen.Product.%d.sarc.zs", v);
            if (g.has(p)) g.read_zs(p, &b);
        }
    const unsigned char *p;
    size_t n;
    if (b.p) {
        if (in_sarc(b, "LocationMsg/Location.msbt", &p, &n)) msbt_read(p, n, [&](const mini::string &id, const mini::string &s) { t.places.push_back({id, s}); });
        if (in_sarc(b, "ActorMsg/PictureBook.msbt", &p, &n)) {
            mini::vector<Line> cap;
            auto part = [](const mini::string &id, const char *e, mini::string *a) { size_t l = strlen(e); if (id.size() <= l || strcmp(id.c_str() + id.size() - l, e)) return false; *a = id.substr(0, id.size() - l); return true; };
            msbt_read(p, n, [&](const mini::string &id, const mini::string &s) {
                mini::string a;
                if (part(id, "_Name", &a)) t.books.push_back({a, s, ""});
                else if (part(id, "_Caption", &a)) cap.push_back({a, s});
            });
            sort_id(t.books), sort_id(cap);
            for (size_t i = 0, k = 0; i < t.books.size(); i++) {
                while (k < cap.size() && strcmp(cap[k].id.c_str(), t.books[i].id.c_str()) < 0) k++;
                if (k < cap.size() && cap[k].id == t.books[i].id) t.books[i].text = cap[k].text;
            }
        }
        sort_id(t.places);
    }
    b.free();
    SDL_SetAtomicInt(&t.done, 1);
    return 0;
}

void GameText::start(const mini::string &romfs) {
    if (started) return;
    started = true, root = romfs;
    if (!root.empty()) th = SDL_CreateThread(worker, "game texts", this);
    if (!th) SDL_SetAtomicInt(&done, 1);
}
bool GameText::ready() { return started && SDL_GetAtomicInt(&done); }
const char *GameText::place(const char *id) {
    if (!ready() || !id || !*id) return "";
    size_t lo = 0, hi = places.size();
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        int c = strcmp(places[m].id.c_str(), id);
        if (!c) return places[m].text.c_str();
        if (c < 0) lo = m + 1; else hi = m;
    }
    return "";
}
void GameText::stop() { if (th) SDL_WaitThread(th, nullptr); th = nullptr; }

}  // namespace ut
