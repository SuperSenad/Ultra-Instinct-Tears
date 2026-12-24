// [UIT 0475] Ultra Instinct Tears launcher: reading and editing a Tears of the Kingdom 1.4.x save. See saveedit.h.
//
// The file is a table of (hash of a variable's name, value) pairs from offset 0x28, ended by one named MetaData.SaveTypeHash;
// a variable that is an array, string or 64-bit number holds the offset of its data instead of the value. There is no
// checksum. Only fields whose value differs from the file are written, so an unedited save stays byte for byte the same.
// The layout and the name tables are from Marc Robledo's savegame editor (MIT licence, NOTICE-savegame-editor.md).
#include "saveedit.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

#include "save_tables.inc"

namespace ut {
namespace save {

uint32_t murmur3(const char *s, size_t n) {
    const uint32_t c1 = 0xcc9e2d51u, c2 = 0x1b873593u;
    uint32_t h = 0;
    size_t nb = n / 4;
    for (size_t i = 0; i < nb; i++) {
        uint32_t k = (uint8_t)s[i * 4] | (uint32_t)(uint8_t)s[i * 4 + 1] << 8 | (uint32_t)(uint8_t)s[i * 4 + 2] << 16 | (uint32_t)(uint8_t)s[i * 4 + 3] << 24;
        k *= c1; k = (k << 15) | (k >> 17); k *= c2;
        h ^= k; h = (h << 13) | (h >> 19); h = h * 5 + 0xe6546b64u;
    }
    uint32_t k = 0;
    const uint8_t *t = (const uint8_t *)s + nb * 4;
    switch (n & 3) {
    case 3: k ^= (uint32_t)t[2] << 16; [[fallthrough]];
    case 2: k ^= (uint32_t)t[1] << 8; [[fallthrough]];
    case 1: k ^= t[0]; k *= c1; k = (k << 15) | (k >> 17); k *= c2; h ^= k;
    }
    h ^= (uint32_t)n;
    h ^= h >> 16; h *= 0x85ebca6bu; h ^= h >> 13; h *= 0xc2b2ae35u; h ^= h >> 16;
    return h;
}

// ---------------------------------------------------------------- field tables

#define F(h, t, p) {h, t, p, 1, 0}
static const FieldSpec kWeapon[] = {
    F("Pouch.Weapon.Content.Name", T_STR, "id"), F("Pouch.Weapon.Content.Life", T_INT, "durability"),
    F("Pouch.Weapon.Content.Effect.Type", T_ENUM, "modifier"), F("Pouch.Weapon.Content.Effect.Value", T_INT, "modifierValue"),
    F("Pouch.Weapon.Content.Combined.Name", T_STR, "fuseId"), F("Pouch.Weapon.Content.Combined.Life", T_INT, "fuseDurability"),
    F("Pouch.Weapon.Content.ExtraLife", T_INT, "extraDurability"), F("Pouch.Weapon.Content.RecordExtraLife", T_INT, "recordExtraDurability")};
static const FieldSpec kBow[] = {
    F("Pouch.Bow.Content.Name", T_STR, "id"), F("Pouch.Bow.Content.Life", T_INT, "durability"),
    F("Pouch.Bow.Content.Effect.Type", T_ENUM, "modifier"), F("Pouch.Bow.Content.Effect.Value", T_INT, "modifierValue")};
static const FieldSpec kShield[] = {
    F("Pouch.Shield.Content.Name", T_STR, "id"), F("Pouch.Shield.Content.Life", T_INT, "durability"),
    F("Pouch.Shield.Content.Effect.Type", T_ENUM, "modifier"), F("Pouch.Shield.Content.Effect.Value", T_INT, "modifierValue"),
    F("Pouch.Shield.Content.Combined.Name", T_STR, "fuseId"), F("Pouch.Shield.Content.Combined.Life", T_INT, "fuseDurability"),
    F("Pouch.Shield.Content.ExtraLife", T_INT, "extraDurability")};
static const FieldSpec kArmor[] = {F("Pouch.Armor.Content.Name", T_STR, "id"), F("Pouch.Armor.Content.ColorVariation", T_ENUM, "dyeColor")};
static const FieldSpec kArrow[] = {F("Pouch.Arrow.Content.Name", T_STR, "id"), F("Pouch.Arrow.Content.StockNum", T_INT, "quantity")};
static const FieldSpec kMaterial[] = {
    F("Pouch.Material.Content.Name", T_STR, "id"), F("Pouch.Material.Content.StockNum", T_INT, "quantity"),
    F("Pouch.Material.Content.GetOrder", T_INT, "getOrder"), F("Pouch.Material.Content.UseOrder", T_INT, "useOrder")};
static const FieldSpec kFood[] = {
    F("Pouch.Food.Content.Name", T_STR, "id"), F("Pouch.Food.Content.StockNum", T_INT, "quantity"),
    F("Pouch.Food.Content.LifeRecover", T_INT, "heartsHeal"), F("Pouch.Food.Content.Effect.Type", T_ENUM, "effect"),
    F("Pouch.Food.Content.Effect.Level", T_INT, "effectMultiplier"), F("Pouch.Food.Content.Effect.Time", T_INT, "effectTime"),
    F("Pouch.Food.Content.Price", T_INT, "price"),
    {"Pouch.Food.Content.MaterialName", T_STR, "recipe0", 5, 0}, {"Pouch.Food.Content.MaterialName", T_STR, "recipe1", 5, 1},
    {"Pouch.Food.Content.MaterialName", T_STR, "recipe2", 5, 2}, {"Pouch.Food.Content.MaterialName", T_STR, "recipe3", 5, 3},
    {"Pouch.Food.Content.MaterialName", T_STR, "recipe4", 5, 4}};
static const FieldSpec kDevice[] = {
    F("Pouch.SpecialParts.Content.Name", T_STR, "id"), F("Pouch.SpecialParts.Content.StockNum", T_INT, "quantity"),
    F("Pouch.SpecialParts.Content.UseOrder", T_INT, "useOrder")};
static const FieldSpec kKey[] = {F("Pouch.KeyItem.Content.Name", T_STR, "id"), F("Pouch.KeyItem.Content.StockNum", T_INT, "quantity")};
static const FieldSpec kHorse[] = {
    F("OwnedHorseList.ActorName", T_STR, "id"), F("OwnedHorseList.Name", T_WSTR, "name"), F("OwnedHorseList.Mane", T_ENUM, "mane"),
    F("OwnedHorseList.Saddle", T_ENUM, "saddles"), F("OwnedHorseList.Rein", T_ENUM, "reins"), F("OwnedHorseList.Familiarity", T_FLOAT, "bond"),
    F("OwnedHorseList.IsFamiliarityChecked", T_BOOL, "bondChecked"), F("OwnedHorseList.Toughness", T_INT, "statsStrength"),
    F("OwnedHorseList.Speed", T_INT, "statsSpeed"), F("OwnedHorseList.ChargeNum", T_INT, "statsStamina"),
    F("OwnedHorseList.HorsePower", T_INT, "statsPull"), F("OwnedHorseList.HorseType", T_INT, "horseType"),
    F("OwnedHorseList.ColorType", T_INT, "colorType"), F("OwnedHorseList.FootType", T_INT, "footType")};
#undef F

const FieldSpec *fields(Cat c, int *n) {
#define R(a) { *n = (int)(sizeof a / sizeof *a); return a; }
    switch (c) {
    case C_WEAPON: R(kWeapon) case C_BOW: R(kBow) case C_SHIELD: R(kShield) case C_ARMOR: R(kArmor) case C_ARROW: R(kArrow)
    case C_MATERIAL: R(kMaterial) case C_FOOD: R(kFood) case C_DEVICE: R(kDevice) case C_KEY: R(kKey) case C_HORSE: R(kHorse)
    default: break;
    }
#undef R
    *n = 0;
    return nullptr;
}

int field_index(Cat c, const char *prop) {
    int n;
    const FieldSpec *f = fields(c, &n);
    for (int i = 0; i < n; i++)
        if (!strcmp(f[i].prop, prop)) return i;
    return -1;
}

const char *cat_title(Cat c) {
    static const char *t[] = {"Weapons", "Bows", "Shields", "Armor", "Arrows", "Materials", "Food", "Zonai devices", "Key items", "Horses"};
    return c >= 0 && c < C_COUNT ? t[c] : "";
}

// ---------------------------------------------------------------- the file

static int cmp_idx(const void *a, const void *b) {
    const uint32_t *x = (const uint32_t *)a, *y = (const uint32_t *)b;
    if (x[0] != y[0]) return x[0] < y[0] ? -1 : 1;
    return x[1] < y[1] ? -1 : x[1] > y[1];
}

uint32_t Save::u32(int off) const {
    if (off < 0 || (size_t)off + 4 > data.size()) return 0;
    const uint8_t *p = (const uint8_t *)data.data() + off;
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
void Save::put_u32(int off, uint32_t v) {
    if (off < 0 || (size_t)off + 4 > data.size()) return;
    for (int i = 0; i < 4; i++) data[off + i] = (char)(v >> (8 * i));
}
float Save::f32(int off) const { uint32_t b = u32(off); float f; memcpy(&f, &b, 4); return f; }

bool Save::load(const mini::string &bytes, mini::string *why) {
    loaded = false;
    auto fail = [&](const char *m) { if (why) *why = m; return false; };
    if (bytes.size() != (size_t)kSaveSize) {
        if (bytes.size() >= 2307552 && bytes.size() < 4194304) return fail("This save was made by another version of the game. Start the game, load it and save once, then try again.");
        return fail("This file is not a save the editor can read.");
    }
    data = bytes;
    if (u32(0) != (uint32_t)kMagic || u32(4) != (uint32_t)kHeader || u32(8) != (uint32_t)kMetaStart)
        return fail("This save was made by another version of the game. Start the game, load it and save once, then try again.");
    mini::vector<uint32_t> &ix = idx;
    ix.clear();
    table_end = 0;
    for (size_t i = 0x28; i + 8 <= data.size(); i += 8) {
        uint32_t h = u32((int)i);
        ix.push_back(h), ix.push_back((uint32_t)i + 4);
        if (h == 0xa3db7114u) { table_end = (uint32_t)i + 4; break; }
    }
    if (!table_end) return fail("This save looks damaged, so it is left alone.");
    qsort(ix.data(), ix.size() / 2, 8, cmp_idx);
    static const char *need[] = {"PlayerStatus.CurrentRupee", "PlayerStatus.MaxLife", "PlayerStatus.MaxStamina", "PlayerStatus.MaxEnergy", "HorseInnMemberPoint"};
    for (const char *n : need)
        if (slot(n) < 0) return fail("This save looks damaged, so it is left alone.");
    if (array("Pouch.Weapon.ValidNum") < 0 || array("Pouch.Bow.ValidNum") < 0 || array("Pouch.Shield.ValidNum") < 0)
        return fail("This save looks damaged, so it is left alone.");
    loaded = true;
    return true;
}

int Save::slot(uint32_t h) const {
    size_t lo = 0, hi = idx.size() / 2;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (idx[m * 2] < h) lo = m + 1; else hi = m;
    }
    if (lo < idx.size() / 2 && idx[lo * 2] == h) return (int)idx[lo * 2 + 1];
    return -1;
}

int Save::array(const char *name) const {
    int s = slot(name);
    if (s < 0) return -1;
    uint32_t p = u32(s);
    if (p < 0x28 || (size_t)p + 4 > data.size()) return -1;
    return (int)p;
}

bool Save::get_u32(const char *name, uint32_t *v) const { int s = slot(name); if (s < 0) return false; *v = u32(s); return true; }
bool Save::set_u32(const char *name, uint32_t v) { int s = slot(name); if (s < 0 || u32(s) == v) return false; put_u32(s, v); return true; }
bool Save::get_f32(const char *name, float *v) const { int s = slot(name); if (s < 0) return false; *v = f32(s); return true; }
bool Save::set_f32(const char *name, float v) { uint32_t b; memcpy(&b, &v, 4); return set_u32(name, b); }
bool Save::get_arr_u32(const char *name, int index, uint32_t *v) const {
    int a = array(name);
    if (a < 0 || index < 0 || index >= array_len(a) || (size_t)a + 4 + (size_t)(index + 1) * 4 > data.size()) return false;
    *v = u32(a + 4 + index * 4);
    return true;
}
bool Save::set_arr_u32(const char *name, int index, uint32_t v) {
    uint32_t cur;
    if (!get_arr_u32(name, index, &cur) || cur == v) return false;
    put_u32(array(name) + 4 + index * 4, v);
    return true;
}

// ---- elements

static int elem_size(FT t) { return t == T_STR ? 0x40 : t == T_WSTR ? 0x20 : 4; }

static void utf16_to_8(const uint8_t *p, int n16, mini::string *out) {
    out->clear();
    for (int i = 0; i < n16; i++) {
        unsigned c = p[i * 2] | p[i * 2 + 1] << 8;
        if (!c) break;
        if (c >= 0xd800 && c < 0xe000) c = '?';
        if (c < 0x80) out->push_back((char)c);
        else if (c < 0x800) { out->push_back((char)(0xc0 | c >> 6)); out->push_back((char)(0x80 | (c & 63))); }
        else { out->push_back((char)(0xe0 | c >> 12)); out->push_back((char)(0x80 | ((c >> 6) & 63))); out->push_back((char)(0x80 | (c & 63))); }
    }
}
static int utf8_to_16(const mini::string &s, uint16_t *out, int max) {
    int n = 0;
    for (size_t i = 0; i < s.size() && n < max;) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp = '?';
        int len = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 6 && i + 1 < s.size()) cp = (c & 31) << 6 | ((unsigned char)s[i + 1] & 63), len = 2;
        else if ((c >> 4) == 14 && i + 2 < s.size()) cp = (c & 15) << 12 | ((unsigned char)s[i + 1] & 63) << 6 | ((unsigned char)s[i + 2] & 63), len = 3;
        else if (c >= 0xf0) len = 4;
        out[n++] = (uint16_t)cp;
        i += len;
    }
    return n;
}

static bool read_elem(const Save &s, int arr, const FieldSpec &f, int idx, Val *v) {
    int sz = elem_size(f.type);
    if (f.type == T_BOOL) {
        int off = arr + 4 + idx / 8;
        if (off < 0 || (size_t)off >= s.data.size()) return false;
        v->i = ((uint8_t)s.data[off] >> (idx % 8)) & 1;
        return true;
    }
    size_t off = (size_t)arr + 4 + (size_t)idx * sz;
    if (off + sz > s.data.size()) return false;
    const uint8_t *p = (const uint8_t *)s.data.data() + off;
    switch (f.type) {
    case T_STR: { size_t n = 0; while (n < 0x40 && p[n]) n++; v->s = mini::string((const char *)p, n); break; }
    case T_WSTR: utf16_to_8(p, 16, &v->s); break;
    case T_INT: v->i = (int32_t)s.u32((int)off); break;
    case T_UINT: case T_ENUM: v->i = s.u32((int)off); break;
    case T_FLOAT: v->f = s.f32((int)off); break;
    default: break;
    }
    return true;
}

// true when the file changed
static bool write_elem(Save &s, int arr, const FieldSpec &f, int idx, const Val &nv) {
    Val cur;
    if (!read_elem(s, arr, f, idx, &cur)) return false;
    if (f.type == T_BOOL) {
        if (cur.i == (nv.i != 0)) return false;
        int off = arr + 4 + idx / 8;
        uint8_t b = (uint8_t)s.data[off], m = (uint8_t)(1 << (idx % 8));
        s.data[off] = (char)(nv.i ? (b | m) : (b & ~m));
        return true;
    }
    int sz = elem_size(f.type);
    int off = arr + 4 + idx * sz;
    switch (f.type) {
    case T_STR: {
        mini::string t = nv.s.size() > 63 ? nv.s.substr(0, 63) : nv.s;
        if (t == cur.s) return false;
        for (int i = 0; i < 0x40; i++) s.data[off + i] = i < (int)t.size() ? t[i] : 0;
        return true;
    }
    case T_WSTR: {
        if (nv.s == cur.s) return false;
        uint16_t u[16];
        int n = utf8_to_16(nv.s, u, 15);
        for (int i = 0; i < 16; i++) { uint16_t c = i < n ? u[i] : 0; s.data[off + i * 2] = (char)(c & 255); s.data[off + i * 2 + 1] = (char)(c >> 8); }
        return true;
    }
    case T_INT: case T_UINT: case T_ENUM:
        if (cur.i == nv.i) return false;
        s.put_u32(off, (uint32_t)nv.i);
        return true;
    case T_FLOAT: {
        uint32_t a, b;
        memcpy(&a, &cur.f, 4), memcpy(&b, &nv.f, 4);
        if (a == b) return false;
        s.put_u32(off, b);
        return true;
    }
    default: return false;
    }
}

bool Save::read_pouch(Cat c, Pouch *p, mini::string *why) const {
    p->cat = c, p->cap = 0, p->items.clear();
    auto fail = [&](const char *m) { if (why) *why = m; return false; };
    int n;
    const FieldSpec *f = fields(c, &n);
    if (!loaded || !f) return fail("Nothing to show here.");
    int cap = -1;
    mini::vector<int> arr(n);
    for (int k = 0; k < n; k++) {
        arr[k] = array(f[k].hash);
        if (arr[k] < 0) return fail("This part of the save could not be read.");
        int len = array_len(arr[k]);
        if (k == 0) {
            if (len < 0 || len > 4096) return fail("This part of the save could not be read.");
            cap = len;
        }
        int need = cap * f[k].part;
        if (f[k].type == T_BOOL ? (size_t)arr[k] + 4 + (need + 7) / 8 > data.size() : (size_t)arr[k] + 4 + (size_t)need * elem_size(f[k].type) > data.size() || len < need)
            return fail("This part of the save could not be read.");
    }
    p->cap = cap;
    for (int i = 0; i < cap; i++) {
        Entry e;
        e.v.resize(n);
        for (int k = 0; k < n; k++) read_elem(*this, arr[k], f[k], i * f[k].part + f[k].pidx, &e.v[k]);
        if (e.v[0].s.empty()) break;
        p->items.push_back(e);
    }
    return true;
}

int Save::write_pouch(const Pouch &p) {
    int n;
    const FieldSpec *f = fields(p.cat, &n);
    if (!loaded || !f || (int)p.items.size() > p.cap) return -1;
    mini::vector<int> arr(n);
    for (int k = 0; k < n; k++) {
        arr[k] = array(f[k].hash);
        if (arr[k] < 0 || array_len(arr[k]) < p.cap * f[k].part) return -1;
    }
    int changed = 0;
    for (int i = 0; i < (int)p.items.size(); i++) {
        if ((int)p.items[i].v.size() != n) return -1;
        for (int k = 0; k < n; k++) changed += write_elem(*this, arr[k], f[k], i * f[k].part + f[k].pidx, p.items[i].v[k]);
    }
    Val empty;
    for (int i = (int)p.items.size(); i < p.cap; i++) changed += write_elem(*this, arr[0], f[0], i, empty);   // a removed item: its name is cleared
    return changed;
}

// ---------------------------------------------------------------- abilities, stats

static const char *const kAbilityIds[] = {"UltraHand", "OneTouchBond", "Tooreroof", "ReverseRecorder", "AutoBuilder", "AmiiboItem"};
const char *const kAbilityNames[6] = {"Ultrahand", "Fuse", "Ascend", "Recall", "Autobuild", "Amiibo"};
int ability_count() { return 6; }

bool Save::ability(int k) const {
    char a[96], b[96];
    snprintf(a, sizeof a, "IsGet.Obj_%s", kAbilityIds[k]);
    snprintf(b, sizeof b, "IsGetAnyway.Obj_%s", kAbilityIds[k]);
    bool x = false, y = false;
    return get_bool(a, &x) && get_bool(b, &y) && x && y;
}
bool Save::set_ability(int k, bool on) {
    char a[96], b[96];
    snprintf(a, sizeof a, "IsGet.Obj_%s", kAbilityIds[k]);
    snprintf(b, sizeof b, "IsGetAnyway.Obj_%s", kAbilityIds[k]);
    bool ch = set_u32(a, on);
    ch |= set_u32(b, on);
    return ch;
}

const Opt kStaminaOpts[] = {
    {"1148846080", "1 wheel"}, {"1150681088", "1 wheel + 1/5"}, {"1152319488", "1 wheel + 2/5"}, {"1153957888", "1 wheel + 3/5"},
    {"1155596288", "1 wheel + 4/5"}, {"1157234688", "2 wheels"}, {"1158250496", "2 wheels + 1/5"}, {"1159069696", "2 wheels + 2/5"},
    {"1159888896", "2 wheels + 3/5"}, {"1160708096", "2 wheels + 4/5"}, {"1161527296", "3 wheels"}, {"1342177279", "Unlimited"}};
const int kStaminaOptCount = (int)(sizeof kStaminaOpts / sizeof *kStaminaOpts);

bool read_stats(const Save &s, Stats *st) {
    if (!s.loaded) return false;
    bool ok = s.get_u32("PlayerStatus.CurrentRupee", &st->rupees) && s.get_u32("PlayerStatus.MaxLife", &st->hearts) &&
              s.get_u32("PlayerStatus.MaxStamina", &st->stamina_bits) && s.get_f32("PlayerStatus.MaxEnergy", &st->battery) &&
              s.get_u32("HorseInnMemberPoint", &st->pony);
    s.get_arr_u32("Pouch.Weapon.ValidNum", 0, &st->sword);
    s.get_arr_u32("Pouch.Bow.ValidNum", 0, &st->bow);
    s.get_arr_u32("Pouch.Shield.ValidNum", 0, &st->shield);
    int pt = s.slot(0xe573f564u);
    st->playtime = pt >= 0 ? s.u32(pt) : 0;
    return ok;
}
bool write_stats(Save &s, const Stats &st) {
    bool ch = s.set_u32("PlayerStatus.CurrentRupee", st.rupees);
    ch |= s.set_u32("PlayerStatus.MaxLife", st.hearts);
    ch |= s.set_u32("PlayerStatus.MaxStamina", st.stamina_bits);
    ch |= s.set_f32("PlayerStatus.MaxEnergy", st.battery);
    ch |= s.set_u32("HorseInnMemberPoint", st.pony);
    ch |= s.set_arr_u32("Pouch.Weapon.ValidNum", 0, st.sword);
    ch |= s.set_arr_u32("Pouch.Bow.ValidNum", 0, st.bow);
    ch |= s.set_arr_u32("Pouch.Shield.ValidNum", 0, st.shield);
    return ch;
}
mini::string playtime_text(uint32_t t) {
    char b[48];
    snprintf(b, sizeof b, "%u h %02u min", t / 3600, (t / 60) % 60);
    return b;
}

// ---------------------------------------------------------------- tables

static int cmp_name(const void *k, const void *e) { return strcmp((const char *)k, ((const TName *)e)->id); }
const char *item_name(const char *id) {
    if (!id || !*id) return "";
    const TName *r = (const TName *)bsearch(id, kNames, sizeof kNames / sizeof *kNames, sizeof *kNames, cmp_name);
    return r && r->name && *r->name ? r->name : id;
}

IdList cat_ids(Cat c) {
#define L(a) return {a, (int)(sizeof a / sizeof *a)};
    switch (c) {
    case C_WEAPON: L(kWeaponsIds) case C_BOW: L(kBowsIds) case C_SHIELD: L(kShieldsIds) case C_ARMOR: L(kArmorsIds)
    case C_ARROW: L(kArrowsIds) case C_MATERIAL: L(kMaterialsIds) case C_FOOD: L(kFoodIds) case C_DEVICE: L(kDevicesIds)
    case C_KEY: L(kKeyIds) case C_HORSE: L(kHorsesIds) default: break;
    }
#undef L
    return {nullptr, 0};
}

static int lookup_int(const TInt *t, int n, const char *id, int def) {
    for (int i = 0; i < n; i++) if (!strcmp(t[i].id, id)) return t[i].v;
    return def;
}
int default_durability(const char *id) { return lookup_int(kDefDur, (int)(sizeof kDefDur / sizeof *kDefDur), id, 70); }
int fuse_durability(const char *id) { return lookup_int(kFuseDur, (int)(sizeof kFuseDur / sizeof *kFuseDur), id, 25); }
int max_quantity(const char *id) { return lookup_int(kMaxQty, (int)(sizeof kMaxQty / sizeof *kMaxQty), id, 999); }
const char *pristine_of(const char *id) {
    for (const TPair &p : kPristine) if (!strcmp(p.a, id)) return p.b;
    return nullptr;
}
static const TArmor *armor_info(const char *id) {
    for (const TArmor &a : kArmorInfo) if (!strcmp(a.id, id)) return &a;
    return nullptr;
}
const char *armor_upgrade(const char *id) { const TArmor *a = armor_info(id); return a ? a->up : nullptr; }
bool armor_dyeable(const char *id) { const TArmor *a = armor_info(id); return a && a->dye; }
const char *armor_base(const char *id) { const TArmor *a = armor_info(id); return a ? a->base : id; }
bool key_countable(const char *id) {
    for (const char *k : kKeyCountable) if (!strcmp(k, id)) return true;
    return false;
}
OptList fusion_options() { return {(const Opt *)kFusion, (int)(sizeof kFusion / sizeof *kFusion)}; }

OptList options(Cat c, const char *prop) {
#define L(a) return {(const Opt *)a, (int)(sizeof a / sizeof *a)};
    if (!strcmp(prop, "modifier")) {
        if (c == C_WEAPON) L(kOptWeaponMod)
        if (c == C_BOW) L(kOptBowMod)
        if (c == C_SHIELD) L(kOptShieldMod)
    }
    if (c == C_FOOD && !strcmp(prop, "effect")) L(kOptFoodEffect)
    if (c == C_ARMOR && !strcmp(prop, "dyeColor")) L(kOptDye)
    if (c == C_HORSE) {
        if (!strcmp(prop, "mane")) L(kOptMane)
        if (!strcmp(prop, "saddles")) L(kOptSaddle)
        if (!strcmp(prop, "reins")) L(kOptRein)
    }
#undef L
    return {nullptr, 0};
}

mini::string item_label(const Entry &e, Cat c) {
    if (e.v.empty()) return "";
    if (c == C_HORSE) {
        mini::string n = e.v[1].s.empty() ? mini::string("Unnamed") : e.v[1].s;
        return n + " (" + item_name(e.v[0].s.c_str()) + ")";
    }
    return item_name(e.v[0].s.c_str());
}

// ---------------------------------------------------------------- item rules

static Val &V(Entry &e, Cat c, const char *prop) { static Val dummy; int k = field_index(c, prop); if (k < 0) { dummy = Val(); return dummy; } return e.v[k]; }
static const Val &VC(const Entry &e, Cat c, const char *prop) { static Val dummy; int k = field_index(c, prop); if (k < 0) { dummy = Val(); return dummy; } return e.v[k]; }
static Cat cat_of(const Entry &e) { return e.v.size() == 8 ? C_WEAPON : e.v.size() == 7 ? C_SHIELD : C_BOW; }

Entry make_entry(Cat c, const char *id) {
    int n;
    fields(c, &n);
    Entry e;
    e.v.resize(n);
    e.v[0].s = id;
    uint32_t none = hash("None");
    switch (c) {
    case C_WEAPON: case C_BOW: case C_SHIELD:
        V(e, c, "durability").i = default_durability(id);
        V(e, c, "modifier").i = none;
        if (c == C_WEAPON) V(e, c, "recordExtraDurability").i = -1;
        break;
    case C_ARMOR: V(e, c, "dyeColor").i = none; break;
    case C_ARROW: case C_MATERIAL: case C_DEVICE: V(e, c, "quantity").i = 1; break;
    case C_FOOD:
        V(e, c, "quantity").i = 1, V(e, c, "heartsHeal").i = 4, V(e, c, "effect").i = none, V(e, c, "price").i = 1;
        break;
    case C_KEY: V(e, c, "quantity").i = key_countable(id) ? 1 : -1; break;
    default: break;
    }
    return e;
}

int max_durability(const Entry &e) {
    Cat c = cat_of(e);
    int d = default_durability(VC(e, c, "id").s.c_str());
    int64_t m = VC(e, c, "modifier").i;
    if (m == hash("DurabilityUp") || m == hash("DurabilityUpPlus")) {
        int64_t t = (int64_t)d + VC(e, c, "modifierValue").i;
        return t > 2147483647 ? 2147483647 : (int)t;
    }
    return d;
}
int max_record(const Entry &e) { return cat_of(e) == C_WEAPON ? fuse_durability(VC(e, C_WEAPON, "id").s.c_str()) : 0; }

bool can_restore(const Entry &e) {
    Cat c = cat_of(e);
    if (VC(e, c, "durability").i != max_durability(e)) return true;
    if (c == C_WEAPON) { int64_t r = VC(e, c, "recordExtraDurability").i; return r != -1 && r != max_record(e); }
    return false;
}
bool restore_durability(Entry &e) {
    if (!can_restore(e)) return false;
    Cat c = cat_of(e);
    V(e, c, "durability").i = max_durability(e);
    bool fused = c != C_BOW && !VC(e, c, "fuseId").s.empty();
    if (c == C_WEAPON) {
        if (fused) { int m = fuse_durability(VC(e, c, "id").s.c_str()); V(e, c, "extraDurability").i = m; V(e, c, "recordExtraDurability").i = m; }
        else { V(e, c, "recordExtraDurability").i = -1; V(e, c, "extraDurability").i = 0; }
    }
    if (fused) {
        int dd = default_durability(VC(e, c, "fuseId").s.c_str());
        // the editor only resets the fused part when the table knows it
        const char *fid = VC(e, c, "fuseId").s.c_str();
        bool known = false;
        for (const TInt &t : kDefDur) if (!strcmp(t.id, fid)) known = true;
        if (known) V(e, c, "fuseDurability").i = dd;
    }
    return true;
}
bool can_infinite(const Entry &e) {
    Cat c = cat_of(e);
    return VC(e, c, "modifier").i != hash("DurabilityUpPlus") || VC(e, c, "modifierValue").i != 2100000000;
}
bool set_infinite(Entry &e) {
    if (!can_infinite(e)) return false;
    Cat c = cat_of(e);
    V(e, c, "modifier").i = hash("DurabilityUpPlus");
    V(e, c, "modifierValue").i = 2100000000;
    restore_durability(e);
    return true;
}
bool can_pristine(const Entry &e) {
    if (cat_of(e) != C_WEAPON) return false;
    return pristine_of(VC(e, C_WEAPON, "id").s.c_str()) || (!VC(e, C_WEAPON, "fuseId").s.empty() && pristine_of(VC(e, C_WEAPON, "fuseId").s.c_str()));
}
bool restore_pristine(Entry &e) {
    if (cat_of(e) != C_WEAPON) return false;
    if (const char *p = pristine_of(VC(e, C_WEAPON, "id").s.c_str())) { V(e, C_WEAPON, "id").s = p; return true; }
    if (!VC(e, C_WEAPON, "fuseId").s.empty())
        if (const char *p = pristine_of(VC(e, C_WEAPON, "fuseId").s.c_str())) { V(e, C_WEAPON, "fuseId").s = p; return true; }
    return false;
}

static int64_t clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void normalize(Cat c, Entry &e, const char *prop) {
    if (c == C_WEAPON || c == C_BOW || c == C_SHIELD) {
        int md = max_durability(e);
        if (V(e, c, "durability").i > md) V(e, c, "durability").i = md;
        if (V(e, c, "durability").i < 1) V(e, c, "durability").i = 1;
        if (!strcmp(prop, "modifier")) {
            if (V(e, c, "modifier").i == hash("None")) { V(e, c, "modifierValue").i = 0; restore_durability(e); }
            else if (V(e, c, "modifierValue").i < 1) V(e, c, "modifierValue").i = 1;
        }
        if (c == C_WEAPON) {
            int mr = max_record(e);
            if (V(e, c, "extraDurability").i > mr) V(e, c, "extraDurability").i = mr;
            if (V(e, c, "recordExtraDurability").i > mr) V(e, c, "recordExtraDurability").i = mr;
            if (!strcmp(prop, "fuseId")) {
                if (V(e, c, "recordExtraDurability").i == -1) { V(e, c, "recordExtraDurability").i = mr; V(e, c, "extraDurability").i = mr; }
                else if (V(e, c, "fuseId").s.empty()) V(e, c, "extraDurability").i = 0;
                else V(e, c, "extraDurability").i = V(e, c, "recordExtraDurability").i;
            }
        }
        if (!strcmp(prop, "extraDurability") && c == C_WEAPON) {
            if (!V(e, c, "fuseId").s.empty()) V(e, c, "recordExtraDurability").i = V(e, c, "extraDurability").i;
            else V(e, c, "extraDurability").i = 0;
        }
    } else if (c == C_FOOD) {
        if (!strcmp(prop, "effect") && V(e, c, "effect").i == hash("None")) { V(e, c, "effectMultiplier").i = 0; V(e, c, "effectTime").i = 0; }
        V(e, c, "quantity").i = clamp64(V(e, c, "quantity").i, 1, max_quantity(V(e, c, "id").s.c_str()));
    } else if (c == C_KEY) {
        const char *id = V(e, c, "id").s.c_str();
        if (key_countable(id)) V(e, c, "quantity").i = clamp64(V(e, c, "quantity").i, 1, max_quantity(id));
        else V(e, c, "quantity").i = -1;
    } else if (c == C_ARROW || c == C_MATERIAL || c == C_DEVICE) {
        V(e, c, "quantity").i = clamp64(V(e, c, "quantity").i, 1, max_quantity(V(e, c, "id").s.c_str()));
    }
}

bool fix_flags(Save &s, Cat c, const Entry &e) {
    if (c != C_KEY) return false;
    const mini::string &id = e.v[0].s;
    mini::string name;
    bool ch = false;
    if (id.compare(0, 19, "Obj_SubstituteCloth") == 0 && id.size() > 20) {
        mini::string pat = "Pattern" + id.substr(20);
        if (pat == "PatternDefault") pat = "Default";
        ch |= s.set_u32(("OwnedParasailPattern." + pat).c_str(), 1);
    } else if (id.compare(0, 15, "GameRomHorseRei") == 0) ch |= s.set_u32(("OwnedCustomizableHorseTack_Reins." + id).c_str(), 1);
    else if (id.compare(0, 15, "GameRomHorseSad") == 0) ch |= s.set_u32(("OwnedCustomizableHorseTack_Saddle." + id).c_str(), 1);
    else if (id == "Obj_Camera") { ch |= s.set_u32("IsGet.Obj_Camera", 1); ch |= s.set_u32("IsGetAnyway.Obj_Camera", 1); }
    else if (id == "Obj_WarpDLC") {
        ch |= s.set_u32("IsGet.Obj_WarpDLC", 1); ch |= s.set_u32("IsGetAnyway.Obj_WarpDLC", 1);
        ch |= s.set_u32("IsGet.Obj_Warp", 1); ch |= s.set_u32("IsGetAnyway.Obj_Warp", 1);
    }
    return ch;
}

bool fix_arrow_equip(Save &s) {
    uint32_t v;
    if (s.get_arr_u32("Pouch.Arrow.EquipIndex", 0, &v) && (int32_t)v == -1) return s.set_arr_u32("Pouch.Arrow.EquipIndex", 0, 0);
    return false;
}

// ---------------------------------------------------------------- slots and files

static mini::string pj(const mini::string &a, const mini::string &b) {
    if (a.empty()) return b;
    char l = a.back();
    return (l == '/' || l == '\\') ? a + b : a + "/" + b;
}

bool read_file(const mini::string &path, mini::string *out) {
    size_t n = 0;
    void *d = SDL_LoadFile(path.c_str(), &n);
    if (!d) return false;
    out->clear();
    out->append((const char *)d, n);
    SDL_free(d);
    return true;
}

bool write_file_atomic(const mini::string &path, const mini::string &bytes, mini::string *why) {
    mini::string tmp = path + ".uit-tmp";
    if (!SDL_SaveFile(tmp.c_str(), bytes.data(), bytes.size())) { if (why) *why = "The save could not be written."; SDL_RemovePath(tmp.c_str()); return false; }
    SDL_PathInfo pi;
    if (!SDL_GetPathInfo(tmp.c_str(), &pi) || pi.size != bytes.size()) { if (why) *why = "The save could not be written completely."; SDL_RemovePath(tmp.c_str()); return false; }
    if (!SDL_RenamePath(tmp.c_str(), path.c_str())) { if (why) *why = "The save could not be replaced."; SDL_RemovePath(tmp.c_str()); return false; }
    return true;
}

struct Names { mini::vector<mini::string> v; };
static SDL_EnumerationResult SDLCALL names_cb(void *u, const char *, const char *name) { static_cast<Names *>(u)->v.push_back(name); return SDL_ENUM_CONTINUE; }
static mini::vector<mini::string> list_dir(const mini::string &d) {
    Names n;
    SDL_EnumerateDirectory(d.c_str(), names_cb, &n);
    return n.v;
}

static const char *kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

static void caption_info(SlotInfo *si) {
    mini::string c;
    if (!read_file(pj(si->dir, "caption.sav"), &c) || c.size() < 0x1c8) return;
    auto rd = [&](uint32_t h, uint32_t *out) {
        for (int i = 0x28; i < 0x1c0; i += 8) {
            const uint8_t *p = (const uint8_t *)c.data() + i;
            uint32_t k = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
            if (k == h) { const uint8_t *q = p + 4; *out = q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24; return true; }
        }
        return false;
    };
    uint32_t y, mi, h, mo, d;
    if (rd(0x9811A3F7u, &y) && rd(0x27853BF7u, &mi) && rd(0x23F3D75Eu, &h) && rd(0xDFD840D3u, &mo) && rd(0xBD46F485u, &d) && mo >= 1 && mo <= 12 && y > 2000 && y < 3000) {
        char b[64];
        snprintf(b, sizeof b, "%u %s %u, %02u:%02u", d, kMonths[mo - 1], y, h % 24, mi % 60);
        si->when = b;
    }
    for (int i = 0x28; i < 0x1c0; i += 8) {
        const uint8_t *p = (const uint8_t *)c.data() + i;
        uint32_t k = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        if (k == 0x25F03CAAu) si->autosave = p[4] == 1;
    }
    for (size_t i = 0x28; i + 8 <= c.size() && i < 0x1e0; i += 8) {   // [UIT 0586] the place: a text of up to 64 bytes elsewhere in the file
        const uint8_t *p = (const uint8_t *)c.data() + i;
        uint32_t k = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24, o = p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
        if (k != 0xf74e0e8eu) continue;
        for (size_t n = 0; n < 64 && (size_t)o + n < c.size() && c[o + n]; n++) si->place += c[o + n];
        break;
    }
    SDL_PathInfo pi;
    if (SDL_GetPathInfo(pj(si->dir, "caption.sav").c_str(), &pi)) si->photo = pi.modify_time;
}

static void walk(const mini::string &dir, const mini::string &account, int depth, mini::vector<SlotInfo> *out) {
    if (depth > 3) return;
    for (const mini::string &n : list_dir(dir)) {
        mini::string full = pj(dir, n);
        SDL_PathInfo pi;
        if (!SDL_GetPathInfo(full.c_str(), &pi) || pi.type != SDL_PATHTYPE_DIRECTORY) continue;
        if (n.size() == 7 && n.compare(0, 6, "slot_0") == 0 && n[6] >= '0' && n[6] <= '5') {
            mini::string prog = pj(full, "progress.sav");
            SDL_PathInfo fi;
            if (!SDL_GetPathInfo(prog.c_str(), &fi) || fi.type != SDL_PATHTYPE_FILE) continue;
            SlotInfo si;
            si.dir = full, si.progress = prog, si.account = account, si.number = n[6] - '0', si.mtime = fi.modify_time;
            if (fi.size != (Uint64)kSaveSize) si.note = "Made by another version of the game";
            else {
                mini::string head;
                SDL_IOStream *io = SDL_IOFromFile(prog.c_str(), "rb");
                uint8_t b[12] = {};
                if (io) { SDL_ReadIO(io, b, 12); SDL_CloseIO(io); }
                uint32_t m = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
                uint32_t hd = b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
                uint32_t ms = b[8] | (uint32_t)b[9] << 8 | (uint32_t)b[10] << 16 | (uint32_t)b[11] << 24;
                if (m == (uint32_t)kMagic && hd == (uint32_t)kHeader && ms == (uint32_t)kMetaStart) si.valid = true;
                else si.note = "Made by another version of the game";
            }
            char l[32];
            snprintf(l, sizeof l, "Save slot %d", si.number + 1);
            si.label = l;
            caption_info(&si);
            out->push_back(si);
        } else if (n != "temp" && n != "cache" && n != "romfix-cache")
            walk(full, depth == 0 ? n : account, depth + 1, out);
    }
}

static int cmp_slot(const void *a, const void *b) {
    const SlotInfo *x = (const SlotInfo *)a, *y = (const SlotInfo *)b;
    int c = strcmp(x->account.c_str(), y->account.c_str());
    if (c) return c;
    return x->number - y->number;
}

mini::vector<SlotInfo> list_slots(const mini::string &profile) {
    mini::vector<SlotInfo> out;
    mini::string root = pj(profile, "save");
    SDL_PathInfo pi;
    if (!SDL_GetPathInfo(root.c_str(), &pi) || pi.type != SDL_PATHTYPE_DIRECTORY) return out;
    walk(root, "", 0, &out);
    qsort(out.data(), out.size(), sizeof(SlotInfo), cmp_slot);
    return out;
}

static mini::string stamp_now() {
    SDL_Time t = 0;
    SDL_DateTime dt;
    SDL_GetCurrentTime(&t);
    if (!SDL_TimeToDateTime(t, &dt, true)) return "00000000-000000";
    char b[32];
    snprintf(b, sizeof b, "%04d%02d%02d-%02d%02d%02d", dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    return b;
}

static mini::string backup_prefix(const SlotInfo &s) {
    mini::string a = s.account.empty() ? mini::string("save") : s.account;
    return a + "_slot_0" + mini::to_string(s.number) + "_";
}

bool make_backup(const SlotInfo &s, const mini::string &backups, mini::string *out, mini::string *why) {
    mini::string bytes;
    if (!read_file(s.progress, &bytes)) { if (why) *why = "The save could not be read to back it up."; return false; }
    SDL_CreateDirectory(backups.c_str());
    mini::string base = pj(backups, backup_prefix(s) + stamp_now()), path = base + ".sav";
    for (int k = 2; k < 100; k++) {
        SDL_PathInfo pi;
        if (!SDL_GetPathInfo(path.c_str(), &pi)) break;
        path = base + "-" + mini::to_string(k) + ".sav";
    }
    if (!write_file_atomic(path, bytes, why)) { if (why) *why = "The backup could not be made, so nothing was changed."; return false; }
    if (out) *out = path;
    return true;
}

mini::vector<BackupInfo> list_backups(const SlotInfo &s, const mini::string &backups) {
    mini::vector<BackupInfo> out;
    mini::string pre = backup_prefix(s);
    for (const mini::string &n : list_dir(backups)) {
        if (n.size() < pre.size() + 15 + 4 || n.compare(0, pre.size(), pre) != 0 || n.compare(n.size() - 4, 4, ".sav") != 0) continue;
        BackupInfo b;
        b.path = pj(backups, n);
        b.stamp = n.substr(pre.size(), n.size() - pre.size() - 4);
        const char *t = b.stamp.c_str();
        int Y, M, D, h, mi, se;
        if (sscanf(t, "%4d%2d%2d-%2d%2d%2d", &Y, &M, &D, &h, &mi, &se) == 6 && M >= 1 && M <= 12) {
            char l[64];
            snprintf(l, sizeof l, "%d %s %d, %02d:%02d:%02d", D, kMonths[M - 1], Y, h, mi, se);
            b.label = l;
        } else b.label = b.stamp;
        out.push_back(b);
    }
    // newest first (the stamp sorts as text)
    for (size_t i = 1; i < out.size(); i++)
        for (size_t j = i; j > 0 && strcmp(out[j - 1].stamp.c_str(), out[j].stamp.c_str()) < 0; j--) { BackupInfo t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
    return out;
}

bool journal_pending(const mini::string &profile) {
    return !list_dir(pj(profile, "save-journal")).empty();
}

}  // namespace save
}  // namespace ut
