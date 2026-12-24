// [UIT 0475] Ultra Instinct Tears launcher: reading and editing a Tears of the Kingdom 1.4.x save (progress.sav).
// The save's layout and the name tables come from Marc Robledo's savegame editor (MIT, see NOTICE-savegame-editor.md);
// this is a native rewrite. Nothing here touches the disk except the small file helpers at the end.
#pragma once
#include <stdint.h>
#include "mini.h"

namespace ut {
namespace save {

enum { kSaveSize = 2307856, kHeader = 0x0049e946, kMetaStart = 0x0003c138, kMagic = 0x01020304 };

uint32_t murmur3(const char *s, size_t n);                 // MurmurHash3 x86 32-bit, seed 0 (the save's variable names)
inline uint32_t hash(const char *s) { return murmur3(s, strlen(s)); }

enum Cat { C_WEAPON, C_BOW, C_SHIELD, C_ARMOR, C_ARROW, C_MATERIAL, C_FOOD, C_DEVICE, C_KEY, C_HORSE, C_COUNT };
enum FT { T_STR, T_INT, T_UINT, T_ENUM, T_FLOAT, T_WSTR, T_BOOL };
struct FieldSpec { const char *hash; FT type; const char *prop; int part; int pidx; };   // part > 1: that many array elements per item

const FieldSpec *fields(Cat c, int *n);
int field_index(Cat c, const char *prop);                  // -1 if the category has no such field
const char *cat_title(Cat c);

struct Val { int64_t i = 0; float f = 0; mini::string s; };   // text for T_STR / T_WSTR, f for T_FLOAT, i for the rest (enums: the hash)
struct Entry { mini::vector<Val> v; };                     // one item of a pouch: one Val per field spec

struct Pouch {
    Cat cat = C_WEAPON;
    int cap = 0;                                           // slots in the file
    mini::vector<Entry> items;                             // the filled slots, in order
    bool full() const { return (int)items.size() >= cap; }
};

struct Opt { const char *value, *label; };
struct OptList { const Opt *o; int n; };
OptList options(Cat c, const char *prop);                  // the choices of an enum field (bonus, dye, food effect, mane ...); n = 0: none

struct Save {
    mini::string data;                                     // the file, byte for byte
    uint32_t table_end = 0;
    bool loaded = false;
    mini::vector<uint32_t> idx;                            // sorted pairs: hash, offset of its value

    // Checks size, header and metadata offsets (1.4.x only), finds the variable table and every variable this editor needs.
    // On failure *why is a short sentence for the player.
    bool load(const mini::string &bytes, mini::string *why);

    int slot(uint32_t h) const;                            // offset of the 4-byte value of a variable (-1: not in the save)
    int slot(const char *name) const { return slot(hash(name)); }
    uint32_t u32(int off) const;
    void put_u32(int off, uint32_t v);
    float f32(int off) const;
    // arrays: the offset of their length word (-1 when missing or out of the file) and length
    int array(const char *name) const;
    int array_len(int arr) const { return arr < 0 ? 0 : (int)u32(arr); }

    bool get_u32(const char *name, uint32_t *v) const;
    bool set_u32(const char *name, uint32_t v);            // true when it changed
    bool get_f32(const char *name, float *v) const;
    bool set_f32(const char *name, float v);
    bool get_arr_u32(const char *name, int index, uint32_t *v) const;
    bool set_arr_u32(const char *name, int index, uint32_t v);
    bool get_bool(const char *name, bool *v) const { uint32_t x; if (!get_u32(name, &x)) return false; *v = x != 0; return true; }

    bool read_pouch(Cat c, Pouch *p, mini::string *why) const;
    int write_pouch(const Pouch &p);                       // fields changed (only those are written); -1 on a bad pouch

    // abilities (Ultrahand, Fuse, Ascend, Recall, Autobuild, amiibo): the two flags the game checks
    bool ability(int k) const;
    bool set_ability(int k, bool on);
};

extern const char *const kAbilityNames[6];                 // labels
int ability_count();

// ---- tables
const char *item_name(const char *id);                     // the English name, or the id itself
mini::string item_label(const Entry &e, Cat c);            // what the list shows for an item
struct IdList { const char *const *ids; int n; };
IdList cat_ids(Cat c);
int default_durability(const char *id);                    // 70 when the table has none
int fuse_durability(const char *id);                       // 25 when the table has none
const char *pristine_of(const char *id);                   // nullptr when it is not a decayed weapon
const char *armor_upgrade(const char *id);                 // the next level's id, nullptr at the top
bool armor_dyeable(const char *id);
const char *armor_base(const char *id);
bool key_countable(const char *id);
int max_quantity(const char *id);                          // 999 unless the table says more
OptList fusion_options();

// ---- rules for items (from the editor)
Entry make_entry(Cat c, const char *id);                   // a new item with sensible values
int max_durability(const Entry &e);
int max_record(const Entry &e);
bool can_restore(const Entry &e);
bool restore_durability(Entry &e);
bool can_infinite(const Entry &e);
bool set_infinite(Entry &e);
bool can_pristine(const Entry &e);
bool restore_pristine(Entry &e);
// The same fix-ups the editor makes after one field changed (prop: that field's name; "" after the id changed).
void normalize(Cat c, Entry &e, const char *prop);
bool fix_flags(Save &s, Cat c, const Entry &e);            // flags the game needs for a key item that was added or changed
bool fix_arrow_equip(Save &s);

// ---- stats
struct Stats { uint32_t rupees = 0, hearts = 0, stamina_bits = 0, pony = 0, playtime = 0; float battery = 0; uint32_t sword = 0, bow = 0, shield = 0; };
bool read_stats(const Save &s, Stats *st);
bool write_stats(Save &s, const Stats &st);                // returns true when something changed
extern const Opt kStaminaOpts[];                           // value = decimal of the raw bits
extern const int kStaminaOptCount;
mini::string playtime_text(uint32_t secs);

// ---- slots on disk
struct SlotInfo {
    mini::string dir, progress, label, when;               // when: "2 Dec 2026, 11:05" from caption.sav ("" if unknown)
    mini::string account;                                  // the folder above slot_0N
    int number = 0;
    bool autosave = false, valid = false;
    mini::string note;                                     // why it is not editable
    int64_t mtime = 0;
    mini::string place;                                    // [UIT 0586] where it was saved, by the game's id ("TowerR01")
    int64_t photo = 0;                                     // when caption.sav was written
};
mini::vector<SlotInfo> list_slots(const mini::string &profile);
bool read_file(const mini::string &path, mini::string *out);
bool write_file_atomic(const mini::string &path, const mini::string &bytes, mini::string *why);
// Copies the save to backups/<account>_slot_NN_<stamp>.sav; the new path in *out.
bool make_backup(const SlotInfo &s, const mini::string &backups, mini::string *out, mini::string *why);
struct BackupInfo { mini::string path, stamp, label; };
mini::vector<BackupInfo> list_backups(const SlotInfo &s, const mini::string &backups);
bool journal_pending(const mini::string &profile);         // save-journal holds files: the game stopped in the middle of a save

}  // namespace save
}  // namespace ut
