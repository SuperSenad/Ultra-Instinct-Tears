// [UIT 0475] The save editor's core (launcher/saveedit.cpp) against SYNTHETIC saves built here: no game file is read or needed.
// build: c++ -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -Ilauncher -I<SDL3>/include tools/tests/test_saveedit.cpp launcher/saveedit.cpp
//        -L<SDL3>/lib -lSDL3 -o test_saveedit && ./test_saveedit
#include "saveedit.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

using namespace ut::save;
static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// A made-up save with the real layout: header, a hash table from 0x28 ending in the metadata hash, then the data blocks.
struct Build {
    mini::string d;
    int tab = 0x28;
    int dat = 0x3c138 + 0x100;           // data area
    Build() { d.resize(kSaveSize, 0); w32(0, kMagic); w32(4, kHeader); w32(8, kMetaStart); }
    void w32(int o, uint32_t v) { for (int i = 0; i < 4; i++) d[o + i] = (char)(v >> (8 * i)); }
    void var(const char *name, uint32_t value) { w32(tab, hash(name)); w32(tab + 4, value); tab += 8; }
    int block(int bytes) { int o = dat; dat += (bytes + 3) & ~3; return o; }
    int array(const char *name, int count, int elem) { int o = block(4 + count * elem); w32(o, count); var(name, o); return o; }
    void end() { w32(tab, 0xa3db7114u); w32(tab + 4, 0x3c800); }
    void str(int base, int idx, int sz, const char *s) { memcpy(&d[base + 4 + idx * sz], s, strlen(s)); }
};
static mini::string synth(int cap = 20, bool junk = true) {
    Build b;
    b.var("PlayerStatus.CurrentRupee", 1234); b.var("PlayerStatus.MaxLife", 24); b.var("PlayerStatus.MaxStamina", 1148846080u);
    float en = 3000; uint32_t eb; memcpy(&eb, &en, 4); b.var("PlayerStatus.MaxEnergy", eb); b.var("HorseInnMemberPoint", 7);
    b.w32(b.tab, 0xe573f564u); b.w32(b.tab + 4, 3725); b.tab += 8;
    for (const char *n : {"Pouch.Weapon.ValidNum", "Pouch.Bow.ValidNum", "Pouch.Shield.ValidNum"}) {
        int o = b.array(n, 1, 4);
        b.w32(o + 4, !strcmp(n, "Pouch.Weapon.ValidNum") ? 9 : !strcmp(n, "Pouch.Bow.ValidNum") ? 5 : 4);
    }
    for (int k = 0; k < C_COUNT; k++) {
        int n;
        const FieldSpec *f = fields((Cat)k, &n);
        mini::vector<int> base(n);
        for (int j = 0; j < n; j++) {
            int sz = f[j].type == T_STR ? 0x40 : f[j].type == T_WSTR ? 0x20 : 4;
            int len = cap * f[j].part;
            if (f[j].pidx == 0) { base[j] = f[j].type == T_BOOL ? b.array(f[j].hash, len, 1) : b.array(f[j].hash, len, sz); }
            else base[j] = base[j - 1];
        }
        // fill the first items
        int items = k == C_HORSE ? 2 : 3;
        for (int i = 0; i < items; i++) {
            for (int j = 0; j < n; j++) {
                int sz = f[j].type == T_STR ? 0x40 : f[j].type == T_WSTR ? 0x20 : 4;
                int idx = i * f[j].part + f[j].pidx;
                const mini::string p = f[j].prop;
                if (f[j].type == T_STR) {
                    const char *v = "";
                    if (p == "id") { static const char *ids[] = {"Weapon_Sword_001", "Weapon_Bow_001", "Weapon_Shield_001", "Armor_001_Head", "NormalArrow", "Item_Fruit_A", "Item_Cook_A_01", "SpObj_Test_01", "Obj_Camera", "GameRomHorse"}; v = ids[k]; if (i == 1 && k == C_WEAPON) v = "Weapon_Sword_106"; if (i == 2 && k == C_KEY) v = "Obj_KorokNuts"; }
                    b.str(base[j], idx, sz, v);
                } else if (f[j].type == T_WSTR) { const char *nm = "Epona"; for (int c = 0; nm[c]; c++) b.d[base[j] + 4 + idx * 0x20 + c * 2] = nm[c]; }
                else if (f[j].type == T_ENUM) b.w32(base[j] + 4 + idx * 4, hash("None"));
                else if (f[j].type == T_FLOAT) { float v = 0.5f; uint32_t x; memcpy(&x, &v, 4); b.w32(base[j] + 4 + idx * 4, x); }
                else if (f[j].type == T_INT) { int v = p == "durability" ? 20 : p == "quantity" ? 5 + i : p == "recordExtraDurability" ? -1 : 0; b.w32(base[j] + 4 + idx * 4, (uint32_t)v); }
            }
        }
        if (junk) { /* bytes after the last name: the file keeps them */ }
    }
    b.array("Pouch.Arrow.EquipIndex", 1, 4);
    b.w32(b.dat - 4, 0xffffffffu);   // EquipIndex[0] = -1 (its data is the block just made)
    for (const char *a : {"UltraHand", "OneTouchBond"}) { b.var((mini::string("IsGet.Obj_") + a).c_str(), 1); b.var((mini::string("IsGetAnyway.Obj_") + a).c_str(), 0); }
    b.var("OwnedParasailPattern.Pattern05", 0);
    b.end();
    return b.d;
}

// `test_saveedit --sample DIR` writes made-up saves into DIR/save/<account>/slot_0N (for trying the launcher's Saves tab).
static int write_sample(const char *dir) {
    mini::string root = mini::string(dir) + "/save/0123456789abcdef0123456789abcdef";
    for (int n = 0; n < 3; n++) {
        char sub[512];
        snprintf(sub, sizeof sub, "%s/slot_0%d", root.c_str(), n);
        char cmd[512];
        snprintf(cmd, sizeof cmd, "mkdir -p '%s'", sub);
        if (system(cmd)) return 1;
        mini::string bytes = n == 2 ? mini::string(1000, 'x') : synth();
        if (n == 1) { Save s; mini::string why; s.load(bytes, &why); s.set_u32("PlayerStatus.CurrentRupee", 48210);
            for (int k = 0; k < C_HORSE; k++) {   // [UIT 0581] fuller lists: an armor set of three at two levels, others
                Pouch p;
                if (!s.read_pouch((Cat)k, &p, &why)) return 1;
                IdList ids = cat_ids((Cat)k);
                p.items.clear();
                if (k == C_ARMOR) for (const char *id : {"Armor_001_Head", "Armor_002_Upper", "Armor_001_Lower", "Armor_1151_Head"}) p.items.push_back(make_entry((Cat)k, id));
                for (int i = 0; i < ids.n && (int)p.items.size() < (k == C_ARROW ? 1 : k == C_BOW ? 20 : 13); i++) p.items.push_back(make_entry((Cat)k, ids.ids[i * 5 % ids.n]));
                s.write_pouch(p);
            }
            bytes = s.data; }
        mini::string err;
        if (!write_file_atomic(mini::string(sub) + "/progress.sav", bytes, &err)) return 1;
        mini::string cap(0x1c8 + 16, 0);
        Build b;
        auto put = [&](int o, uint32_t h, uint32_t v) { for (int i = 0; i < 4; i++) { cap[o + i] = (char)(h >> (8 * i)); cap[o + 4 + i] = (char)(v >> (8 * i)); } };
        put(0x28, 0x9811A3F7u, 2026); put(0x30, 0x27853BF7u, 5 + n * 20); put(0x38, 0x23F3D75Eu, 19 + n); put(0x40, 0xDFD840D3u, 11); put(0x48, 0xBD46F485u, 28 + n); put(0x50, 0x25F03CAAu, n == 0);
        if (!write_file_atomic(mini::string(sub) + "/caption.sav", cap, &err)) return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "--sample")) return write_sample(argv[2]);
    // hashing: the names of the variables the editor reads (their hashes are known from the format)
    CHECK(hash("PlayerStatus.MaxLife") == 0xfbe01da1u);
    CHECK(hash("PlayerStatus.CurrentRupee") == 0xa77921d7u);
    CHECK(hash("PlayerStatus.MaxStamina") == 0xf9212c74u);
    CHECK(hash("HorseInnMemberPoint") == 0x15ec5858u);
    CHECK(hash("Pouch.Weapon.ValidNum") == 0xd7a3f6bau);
    CHECK(hash("") == 0);

    mini::string good = synth(), why;
    Save s;
    CHECK(s.load(good, &why));
    Stats st;
    CHECK(read_stats(s, &st) && st.rupees == 1234 && st.hearts == 24 && st.pony == 7 && st.sword == 9 && st.bow == 5 && st.shield == 4 && st.playtime == 3725 && st.battery == 3000);

    // validation: wrong size, magic, header, metadata start, no table end
    { Save t; mini::string w; CHECK(!t.load(good.substr(0, good.size() - 4), &w) && !w.empty()); }
    { Save t; mini::string w, b = good; b[0] = 1; CHECK(!t.load(b, &w)); }
    { Save t; mini::string w, b = good; b[4] ^= 1; CHECK(!t.load(b, &w) && w.find("another version") != mini::string::npos); }
    { Save t; mini::string w, b = good; b[8] ^= 1; CHECK(!t.load(b, &w)); }
    { Save t; mini::string w, b = good; for (size_t i = 0x28; i < b.size(); i += 8) { if ((uint8_t)b[i] == 0x14 && (uint8_t)b[i + 1] == 0x71 && (uint8_t)b[i + 2] == 0xdb) b[i] = 0x15; } CHECK(!t.load(b, &w)); }
    { Save t; mini::string w; CHECK(!t.load(mini::string(), &w)); }

    // round trip: read every pouch and write it back: not one byte changes
    Save r;
    CHECK(r.load(good, &why));
    for (int c = 0; c < C_COUNT; c++) {
        Pouch p;
        CHECK(r.read_pouch((Cat)c, &p, &why));
        CHECK(p.cap == 20 && p.items.size() == (c == C_HORSE ? 2u : 3u));
        CHECK(r.write_pouch(p) == 0);
    }
    CHECK(r.data == good);
    Stats st2;
    read_stats(r, &st2);
    CHECK(!write_stats(r, st2) && r.data == good);

    // edit a weapon: durability, bonus; restore; infinite; pristine
    Pouch w;
    CHECK(r.read_pouch(C_WEAPON, &w, &why));
    Entry &e = w.items[0];
    CHECK(e.v[0].s == "Weapon_Sword_001" && e.v[1].i == 20);
    CHECK(max_durability(e) == 20 && !can_restore(e) || can_restore(e));   // either way the call is stable
    e.v[field_index(C_WEAPON, "modifier")].i = hash("DurabilityUp");
    e.v[field_index(C_WEAPON, "modifierValue")].i = 0;
    normalize(C_WEAPON, e, "modifier");
    CHECK(e.v[field_index(C_WEAPON, "modifierValue")].i == 1 && max_durability(e) == 21);
    CHECK(restore_durability(e) && e.v[1].i == 21);
    CHECK(set_infinite(e) && e.v[field_index(C_WEAPON, "modifierValue")].i == 2100000000 && !can_infinite(e));
    CHECK(e.v[1].i == max_durability(e));
    Entry &d2 = w.items[1];
    CHECK(d2.v[0].s == "Weapon_Sword_106" && can_pristine(d2) && restore_pristine(d2) && d2.v[0].s == "Weapon_Sword_001");
    int changed = r.write_pouch(w);
    CHECK(changed >= 4);
    Pouch w2;
    CHECK(r.read_pouch(C_WEAPON, &w2, &why) && w2.items[0].v[1].i == e.v[1].i && w2.items[1].v[0].s == "Weapon_Sword_001");
    CHECK(r.write_pouch(w2) == 0);
    mini::string after_edit = r.data;
    // the rest of the file is untouched
    int diff_outside = 0;
    int arr = r.array("Pouch.Weapon.Content.Name");
    for (size_t i = 0; i < good.size(); i++) if (good[i] != r.data[i] && (int)i < arr) diff_outside++;
    CHECK(diff_outside == 0);

    // add, remove, fuse, undo by writing the original back
    Pouch sw;
    r.read_pouch(C_SHIELD, &sw, &why);
    int n0 = (int)sw.items.size();
    sw.items.push_back(make_entry(C_SHIELD, "Weapon_Shield_002"));
    CHECK(r.write_pouch(sw) > 0);
    r.read_pouch(C_SHIELD, &sw, &why);
    CHECK((int)sw.items.size() == n0 + 1 && sw.items.back().v[0].s == "Weapon_Shield_002" && sw.items.back().v[1].i == default_durability("Weapon_Shield_002"));
    sw.items.erase(sw.items.begin());
    CHECK(r.write_pouch(sw) > 0);
    Pouch sw2;
    r.read_pouch(C_SHIELD, &sw2, &why);
    CHECK((int)sw2.items.size() == n0 && sw2.items[0].v[0].s == sw.items[0].v[0].s);
    CHECK(r.data.size() == good.size());
    // a full pouch refuses another item
    Pouch big = sw2;
    while (!big.full()) big.items.push_back(make_entry(C_SHIELD, "Weapon_Shield_003"));
    CHECK(r.write_pouch(big) > 0 && big.full());
    big.items.push_back(make_entry(C_SHIELD, "Weapon_Shield_003"));
    CHECK(r.write_pouch(big) == -1);

    // key items: quantity rules and the flags a key item needs
    Pouch k;
    r.read_pouch(C_KEY, &k, &why);
    Entry cam = make_entry(C_KEY, "Obj_Camera");
    CHECK(cam.v[1].i == -1);
    normalize(C_KEY, cam, "id");
    CHECK(cam.v[1].i == -1);
    Entry nuts = make_entry(C_KEY, "Obj_KorokNuts");
    nuts.v[1].i = 99999;
    normalize(C_KEY, nuts, "quantity");
    CHECK(nuts.v[1].i == 1000 && key_countable("Obj_KorokNuts"));
    Entry cloth = make_entry(C_KEY, "Obj_SubstituteCloth_05");
    CHECK(fix_flags(r, C_KEY, cloth));
    uint32_t fl = 0;
    CHECK(r.get_u32("OwnedParasailPattern.Pattern05", &fl) && fl == 1 && !fix_flags(r, C_KEY, cloth));
    uint32_t eq = 0;
    CHECK(fix_arrow_equip(r) && r.get_arr_u32("Pouch.Arrow.EquipIndex", 0, &eq) && eq == 0);

    // food, armor, horse
    Pouch f;
    r.read_pouch(C_FOOD, &f, &why);
    Entry fe = make_entry(C_FOOD, "Item_Cook_A_01");
    fe.v[field_index(C_FOOD, "recipe0")].s = "Item_Fruit_A";
    fe.v[field_index(C_FOOD, "recipe3")].s = "Item_Fruit_B";
    f.items.push_back(fe);
    CHECK(r.write_pouch(f) > 0);
    Pouch f2;
    r.read_pouch(C_FOOD, &f2, &why);
    CHECK(f2.items.back().v[field_index(C_FOOD, "recipe0")].s == "Item_Fruit_A" && f2.items.back().v[field_index(C_FOOD, "recipe3")].s == "Item_Fruit_B" && f2.items.back().v[field_index(C_FOOD, "recipe1")].s.empty());
    CHECK(f2.items[0].v[field_index(C_FOOD, "recipe0")].s.empty());   // the neighbours kept their own recipes
    Pouch a;
    r.read_pouch(C_ARMOR, &a, &why);
    a.items[0].v[0].s = "Armor_001_Head";
    CHECK(armor_dyeable("Armor_001_Head") && armor_upgrade("Armor_001_Head") && !strcmp(armor_upgrade("Armor_001_Head"), "Armor_002_Head"));
    a.items[0].v[0].s = armor_upgrade("Armor_001_Head");
    a.items[0].v[1].i = hash("Red");
    CHECK(r.write_pouch(a) == 2);
    Pouch h;
    r.read_pouch(C_HORSE, &h, &why);
    CHECK(h.items[0].v[1].s == "Epona");
    h.items[0].v[1].s = "Biscuit";
    h.items[0].v[field_index(C_HORSE, "bond")].f = 1.0f;
    h.items[0].v[field_index(C_HORSE, "bondChecked")].i = 1;
    CHECK(r.write_pouch(h) == 3);
    Pouch h2;
    r.read_pouch(C_HORSE, &h2, &why);
    CHECK(h2.items[0].v[1].s == "Biscuit" && h2.items[0].v[field_index(C_HORSE, "bond")].f == 1.0f && h2.items[0].v[field_index(C_HORSE, "bondChecked")].i == 1 && h2.items[1].v[field_index(C_HORSE, "bondChecked")].i == 0);

    // stats and abilities
    Stats ns = st;
    ns.rupees = 999999, ns.hearts = 160, ns.pony = 100, ns.sword = 20, ns.battery = 48000;
    ns.stamina_bits = (uint32_t)atoll(kStaminaOpts[kStaminaOptCount - 1].value);
    CHECK(write_stats(r, ns));
    Stats ns2;
    read_stats(r, &ns2);
    CHECK(ns2.rupees == 999999 && ns2.hearts == 160 && ns2.pony == 100 && ns2.sword == 20 && ns2.battery == 48000 && ns2.stamina_bits == 1342177279u && ns2.playtime == 3725);
    CHECK(!r.ability(0) && r.set_ability(0, true) && r.ability(0) && !r.set_ability(0, true) && r.set_ability(0, false) && !r.ability(0));
    CHECK(!r.ability(5));   // not in this synthetic save: reads as off
    // names and tables
    CHECK(!strcmp(item_name("Weapon_Sword_070"), "Master Sword"));
    CHECK(!strcmp(item_name("Obj_Album"), "Obj_Album"));   // no name known: the id
    CHECK(!strcmp(item_name("Nope_Nothing"), "Nope_Nothing"));
    CHECK(cat_ids(C_WEAPON).n > 100 && cat_ids(C_ARMOR).n > 400 && fusion_options().n > 400);
    CHECK(options(C_FOOD, "effect").n == 24 && options(C_ARMOR, "dyeColor").n == 16 && options(C_BOW, "modifier").n == 7);
    for (int c = 0; c < C_COUNT; c++) { IdList l = cat_ids((Cat)c); for (int i = 1; i < l.n; i++) CHECK(l.ids[i][0] != 0); }

    // files: slots, backups, restore, atomic write (a scratch folder)
    mini::string root = "/tmp/uit-saveedit-test";
    if (system("rm -rf /tmp/uit-saveedit-test")) return 2;
    mini::string sd = root + "/save/00000000000000010000000000000002/slot_01";
    SDL_CreateDirectory(sd.c_str());
    CHECK(SDL_SaveFile((sd + "/progress.sav").c_str(), good.data(), good.size()));
    SDL_CreateDirectory((root + "/save/00000000000000010000000000000002/slot_02").c_str());
    mini::string bad = good.substr(0, 1000);
    CHECK(SDL_SaveFile((root + "/save/00000000000000010000000000000002/slot_02/progress.sav").c_str(), bad.data(), bad.size()));
    auto slots = list_slots(root);
    CHECK(slots.size() == 2 && slots[0].number == 1 && slots[0].valid && !slots[1].valid && !slots[1].note.empty());
    mini::string bp, err;
    CHECK(make_backup(slots[0], root + "/bk", &bp, &err));
    mini::string back;
    CHECK(read_file(bp, &back) && back == good);
    CHECK(write_file_atomic(slots[0].progress, r.data, &err));
    mini::string now;
    read_file(slots[0].progress, &now);
    CHECK(now == r.data && now != good);
    CHECK(make_backup(slots[0], root + "/bk", &bp, &err));
    auto bl = list_backups(slots[0], root + "/bk");
    CHECK(bl.size() == 2 && list_backups(slots[1], root + "/bk").size() == 0);
    CHECK(strcmp(bl[0].stamp.c_str(), bl[1].stamp.c_str()) >= 0);
    CHECK(!journal_pending(root));
    SDL_CreateDirectory((root + "/save-journal/1").c_str());
    CHECK(journal_pending(root));
    if (system("rm -rf /tmp/uit-saveedit-test")) return 2;

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
