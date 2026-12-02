// [UIT 0475] Dumps the name and item tables of Marc Robledo's savegame editor (MIT licence, see NOTICE-savegame-editor.md)
// as JSON for tools/gen_save_tables.py. Run by hand when the editor's tables change:
//   node tools/gen_save_tables.js <path to savegame-editors/zelda-totk> > build/save_tables.json
// Only the data tables are read: no code of the editor and none of its pictures are used.
const fs = require('fs'), vm = require('vm'), path = require('path');
const dir = process.argv[2];
if (!dir) { console.error('usage: node gen_save_tables.js <zelda-totk folder>'); process.exit(2); }
const ctx = { console };
ctx.hash = (s) => 'h:' + s;
ctx.Variable = { enumToInt: (x) => x, enumToString: (x) => x };
ctx.Locale = { _en: {}, add(lang, obj) { if (lang === 'en') this._en = obj; } };
ctx.window = ctx; ctx.document = {};
vm.createContext(ctx);
const load = (f) => vm.runInContext(fs.readFileSync(path.join(dir, f), 'utf8') + '\n', ctx, { filename: f });
// `function Item(){}` style declarations do not become context properties in a script, so wrap each file
const wrap = (f) => fs.readFileSync(path.join(dir, f), 'utf8');
vm.runInContext([
  wrap('zelda-totk.class.item.js'), wrap('zelda-totk.class.equipment.js'), wrap('zelda-totk.class.armor.js'),
  wrap('zelda-totk.class.horse.js'), wrap('zelda-totk.class.pouch.js'),
  'this.Item=Item;this.Equipment=Equipment;this.Armor=Armor;this.Horse=Horse;this.Pouch=Pouch;'].join('\n'), ctx);
vm.runInContext(fs.readFileSync(path.join(dir, 'locale/zelda-totk.locale.en.js'), 'utf8'), ctx);
const out = {
  names: ctx.Locale._en,
  equipAvail: ctx.Equipment.AVAILABILITY, defaultDur: ctx.Equipment.DEFAULT_DURABILITY, fuseDur: ctx.Equipment.FUSE_DURABILITY,
  pristine: ctx.Equipment.WEAPONS_DECAYED_TO_PRISTINE, fusMat: ctx.Equipment.KNOWN_FUSABLE_MATERIALS, fusObj: ctx.Equipment.KNOWN_FUSABLE_OBJECTS,
  zonaiCapsule: ctx.Equipment.ZONAI_CAPSULE_MAP,
  modifiers: ctx.Equipment.OPTIONS_MODIFIERS,
  itemAvail: ctx.Item.AVAILABILITY, maxQty: ctx.Item.MAXIMUM_QUANTITY, keyCountable: ctx.Item.KEY_COUNTABLE, abilities: ctx.Item.ABILITIES,
  foodEffects: ctx.Item.FOOD_EFFECTS, elixir: ctx.Item.VALID_ELIXIR_EFFECTS,
  armorAvail: ctx.Armor.AVAILABILITY, armorInfo: ctx.Armor.INFO, dyes: ctx.Armor.OPTIONS_DYE_COLORS,
  horseAvail: ctx.Horse.AVAILABILITY, manes: ctx.Horse.MANES, saddles: ctx.Horse.SADDLES, reins: ctx.Horse.REINS,
  horseStats: ctx.Horse.OPTIONS_STATS, horseStamina: ctx.Horse.OPTIONS_STATS_STAMINA, horseDefaults: ctx.Horse.DEFAULT_VALUES,
  structs: ctx.Pouch.Structs,
};
console.log(JSON.stringify(out, null, 1));
