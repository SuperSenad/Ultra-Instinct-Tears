// [UIT 0587] What the Extra tab reads (launcher/hyrule.cpp) and the game's texts (launcher/gametext.cpp), from files made here.
// build: c++ -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -Ilauncher -I<SDL3>/include tools/tests/test_hyrule.cpp launcher/hyrule.cpp launcher/saveedit.cpp
//        -L<SDL3>/lib -lSDL3 -o test_hyrule && ./test_hyrule
#include "hyrule.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
using namespace ut;
static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static void w32(mini::string &d, size_t o, uint32_t v) { for (int i = 0; i < 4; i++) d[o + i] = (char)(v >> (8 * i)); }
static void wf(mini::string &d, size_t o, float f) { uint32_t v; memcpy(&v, &f, 4); w32(d, o, v); }
static uint32_t point(int x, int z, int layer) {
    uint32_t v = (uint32_t)abs(x) << 6 | (x < 0 ? 0x20u : 0) | (uint32_t)abs(z) << 20 | (z < 0 ? 0x80000u : 0);
    return v | (layer == L_Depths ? 0x10 : layer == L_Surface ? 8 : 0);
}
struct Made {   // a save with a table of variables and room for data
    mini::string d;
    int tab = 0x28, dat = 0x3c138 + 0x100;
    Made() { d.resize(save::kSaveSize, 0); w32(d, 0, save::kMagic), w32(d, 4, save::kHeader), w32(d, 8, save::kMetaStart); }
    void var(uint32_t h, uint32_t v) { w32(d, tab, h), w32(d, tab + 4, v), tab += 8; }
    void var(const char *n, uint32_t v) { var(save::hash(n), v); }
    int block(int n) { int o = dat; dat += (n + 3) & ~3; return o; }
    int array(const char *n, int count, int elem) { int o = block(4 + count * elem); w32(d, o, count), var(n, o); return o; }
};
static mini::string cai(char mark) {
    mini::string b;
    b.resize(6688, 0);
    memcpy(&b[0], "CmbAct", 6), b[9] = 1, b[12] = mark;
    return b;
}

int main(int argc, char **argv) {   // `test_hyrule --sample DIR` writes the made-up save as DIR/progress.sav and one of its builds as DIR/other.cai
    {   // the path
        mini::string f;
        f.resize(0x168 + 4 * 100, 0);
        w32(f, 0, 0x01020304), w32(f, 0x164, 100), wf(f, 0x158, -200.5f), wf(f, 0x15c, 240), wf(f, 0x160, 1500);
        w32(f, 0x168, point(-3700, -2900, L_Surface)), w32(f, 0x16c, point(-3690, -2890, L_Surface)), w32(f, 0x174, point(100, 1700, L_Sky)), w32(f, 0x178, point(0, 1690, L_Depths));
        Path3 p;
        CHECK(path_read(f, &p) && p.step.size() == 4 && p.x == -200.5f && p.z == 1500 && p.layer == L_Surface);
        CHECK(p.step[0].x == -3700 && p.step[0].z == -2900 && p.step[0].jump && p.step[0].layer == L_Surface);
        CHECK(!p.step[1].jump && p.step[2].jump && p.step[2].layer == L_Sky && p.step[2].z == 1700 && p.step[3].layer == L_Depths && !p.step[3].jump);
        w32(f, 0x164, 101);
        CHECK(!path_read(f, &p) && p.step.empty());          // more points than the file has
        CHECK(!path_read("", &p) && !path_read(f.substr(0, 0x160), &p));
    }
    int n;
    const MapKind *k = map_kinds(&n);
    CHECK(n == 21 && !strcmp(k[0].name, "Shrines") && k[0].n == 152 && k[3].n == 800);
    for (int i = 0; i < n; i++) for (int j = 0; j < k[i].n; j++) {
        const MapSpot &s = k[i].spot[j];
        CHECK(s.x > -6000 && s.x < 6000 && s.z > -5000 && s.z < 5000 && s.id);
        for (int l = 0; l < j && k[i].n < 200; l++) CHECK(k[i].spot[l].id != s.id);
    }
    for (int j = 0; j < k[1].n; j++) CHECK(spot_layer(k[1].spot[j]) == L_Depths);      // lightroots
    CHECK(spot_layer(k[2].spot[0]) == L_Surface);
    Made m;
    for (const char *v : {"PlayerStatus.CurrentRupee", "PlayerStatus.MaxLife", "PlayerStatus.MaxStamina", "PlayerStatus.MaxEnergy", "HorseInnMemberPoint"}) m.var(v, 4);
    for (const char *v : {"Pouch.Weapon.ValidNum", "Pouch.Bow.ValidNum", "Pouch.Shield.ValidNum"}) m.array(v, 1, 4);
    for (int j = 0; j < k[0].n; j++) m.var((uint32_t)k[0].spot[j].id, j < 5 ? save::hash("Clear") : save::hash("Open"));   // open is not done
    for (int j = 0; j < k[3].n; j++) m.var((uint32_t)k[3].spot[j].id, j % 100 == 7);
    int ix = m.array("AutoBuilder.Draft.Content.Index", 30, 4), pos = m.array("AutoBuilder.Draft.Content.CameraPos", 30, 12), look = m.array("AutoBuilder.Draft.Content.CameraAt", 30, 12);
    int bi = m.block(4 + 30 * 4 + 2 * 6688);
    m.var("AutoBuilder.Draft.Content.CombinedActorInfo", bi);
    w32(m.d, bi, 30);
    for (int i = 0; i < 30; i++) w32(m.d, ix + 4 + i * 4, 0xffffffff);
    mini::string a = cai('a'), b = cai('b');                  // places 0 and 2 have a build, 1 and the rest are empty
    w32(m.d, bi + 4, 6688), memcpy(&m.d[bi + 8], a.c_str(), 6688), w32(m.d, bi + 8 + 6688 + 4, 6688), memcpy(&m.d[bi + 8 + 6688 + 8], b.c_str(), 6688);
    w32(m.d, ix + 4, 5), w32(m.d, ix + 12, 1);
    wf(m.d, pos + 4 + 24, 9);
    int ids = m.block(64);
    for (int j = 0; j < 3; j++) w32(m.d, ids + j * 8, (uint32_t)k[16].spot[j * 2].id), w32(m.d, ids + j * 8 + 4, (uint32_t)(k[16].spot[j * 2].id >> 32));
    m.var(0xa3db7114u, ids);
    save::Save s;
    mini::string why;
    CHECK(s.load(m.d, &why));
    auto count = [&](int i) { mini::vector<bool> f; map_found(s, k[i], &f); CHECK((int)f.size() == k[i].n); int c = 0; for (bool x : f) c += x; return c; };
    CHECK(count(0) == 5 && count(3) == 8 && count(16) == 3 && count(20) == 0 && count(1) == 0);
    mini::vector<Build3> q;
    builds_read(s, &q);
    CHECK(q.size() == 2 && q[0].at == 2 && q[0].number == 1 && q[0].cai[12] == 'b' && q[1].at == 0 && q[1].cai == a);
    mini::string file = build_file(s, q[0]);
    CHECK(file.size() == 6688 + 24 && build_valid(file) && !build_valid(file.substr(1)) && !build_valid(""));
    if (argc > 2 && !strcmp(argv[1], "--sample")) {
        mini::string err;
        return !save::write_file_atomic(mini::string(argv[2]) + "/progress.sav", s.data, &err) || !save::write_file_atomic(mini::string(argv[2]) + "/other.cai", file, &err);
    }
    save::Save t = s;
    CHECK(!build_replace(&t, 1, file) && !build_replace(&t, 30, file) && !build_replace(&t, 0, "CmbAct") && t.data == s.data);   // an empty place has no room
    CHECK(build_replace(&t, 0, file));
    builds_read(t, &q);
    CHECK(q.size() == 2 && q[1].cai[12] == 'b' && t.data.size() == s.data.size() && t.f32(pos + 4) == 9 && t.f32(look + 4) == 0);
    for (size_t i = 0, d = 0; i < s.data.size(); i++) if (s.data[i] != t.data[i]) { d++; CHECK((i >= (size_t)bi + 8 && i < (size_t)bi + 8 + 6688) || (i >= (size_t)pos && i < (size_t)pos + 16)); }
    printf("test_hyrule: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
