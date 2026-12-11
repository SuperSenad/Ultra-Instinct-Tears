    // ================================================================ [UIT 0475] the Saves tab
    // Pick a save slot, then change rupees, hearts, stamina, abilities and items. The save is read into memory when a slot is
    // opened; nothing is written until "Save changes", which first copies the save to backups\save-editor and checks that
    // the file on disk is still the one that was opened. Refused while the game runs (this launcher's game, or any
    // UltraInstinctTears.exe). The file format work is in saveedit.cpp; this is only the page. Included inside struct App.
    struct SvRow {
        enum K { Slot, Num, Choice, Toggle, Link, Action, Pick } k = Link;
        mini::string key, name, sub, value, detail;
        long long cur = 0;                  // Toggle: 0 / 1
        bool on = true, changed = false, accent = false, danger = false;
        mini::function<void(int, int)> step;   // direction, key repeat count (Num, Choice, Toggle)
        mini::function<void()> accept;
    };
    enum SvPage { SP_Slots, SP_Main, SP_Cat, SP_Item, SP_Pick, SP_Backups };
    struct SvState {
        SvPage page = SP_Slots;
        bool scanned = false, journal = false;
        mini::vector<save::SlotInfo> slots;
        int slot = -1;
        save::Save file;
        mini::string orig;                  // the file as it was when the slot was opened
        save::Stats stats, stats0;
        save::Pouch pouch[save::C_COUNT];
        bool pouch_ok[save::C_COUNT] = {};
        bool pouch_dirty[save::C_COUNT] = {};
        mini::string pouch_why[save::C_COUNT];
        bool dirty = false;
        save::Cat cat = save::C_WEAPON;
        int entry = -1;
        int pick = 0;                       // 0 change the item, 1 add an item, 2 fusion, 3 an ingredient
        int recipe = 0;
        mini::vector<save::BackupInfo> backups;
        mini::string want_key;              // the row to focus after the next rebuild
        mini::string note;
        int note_kind = 0;                  // 0 none, 1 plain, 2 warning
    } sv;
    mini::vector<SvRow> svrows;

    static constexpr const char *kGameExe = "UltraInstinctTears.exe";

    mini::string sv_profile() const {
        int si = idx("saves");
        auto r = si >= 0 ? raw(si) : mini::optional<mini::string>();
        mini::string p = r && !r->empty() && *r != "-" ? *r : mini::string("userdata");
        bool abs = p[0] == '/' || p[0] == '\\' || (p.size() > 1 && p[1] == ':');
        return abs ? p : join(dir, p);
    }
    mini::string sv_backup_dir() const { return join(join(dir, "backups"), "save-editor"); }

    bool sv_guard() {
        if (running || process_running(kGameExe)) {
            message("Close the game first", "A save can only be changed while the game is closed, so the game never writes over your changes. Close the game, then open the save again.");
            return false;
        }
        return true;
    }
    const save::SlotInfo *sv_slot() const { return sv.slot >= 0 && sv.slot < (int)sv.slots.size() ? &sv.slots[sv.slot] : nullptr; }
    mini::string sv_slot_name() const { const save::SlotInfo *s = sv_slot(); return s ? s->label : mini::string("Save"); }

    mini::string tab_blurb() const {
        if (tab != TAB_SAVES) return kTabBlurb[tab];
        switch (sv.page) {
        case SP_Slots: return "Change rupees, hearts, stamina, abilities and items in your saves. Close the game first. A backup is made before anything is written.";
        case SP_Main: return sv_slot_name() + (sv_slot() && !sv_slot()->when.empty() ? " (" + sv_slot()->when + ")" : mini::string()) + ". Your changes are kept here until you choose Save changes.";
        case SP_Cat: return sv_slot_name() + "  >  " + save::cat_title(sv.cat);
        case SP_Item: return sv_slot_name() + "  >  " + save::cat_title(sv.cat) + "  >  " + sv_entry_title();
        case SP_Pick: return sv.pick == 2 ? "Pick what is fused. Type to search the list." : sv.pick == 3 ? "Pick an ingredient. Type to search the list." : "Type to search the list, then pick one.";
        case SP_Backups: return "Backups made by this editor before each save. Restoring one puts that save back (the current one is backed up first).";
        }
        return "";
    }
    mini::string sv_entry_title() const {
        if (sv.entry < 0 || sv.entry >= (int)sv.pouch[sv.cat].items.size()) return "";
        return save::item_label(sv.pouch[sv.cat].items[sv.entry], sv.cat);
    }
    mini::string sv_crumb() const {
        mini::string c = "SAVES";
        if (sv.page == SP_Slots) return c;
        c += "  \xC2\xB7  " + sv_slot_name();
        if (sv.page == SP_Cat || sv.page == SP_Item || sv.page == SP_Pick) c += "  \xC2\xB7  " + mini::string(save::cat_title(sv.cat));
        if (sv.page == SP_Backups) c += "  \xC2\xB7  BACKUPS";
        return c;
    }

    // ---- rows
    bool sv_match(const mini::string &text) const {
        if (swords.empty()) return true;
        mini::string n = search_norm(text);
        for (const mini::string &w : swords) if (n.find(w) == mini::string::npos) return false;
        return true;
    }
    void sv_add(SvRow r, float h = 72) {
        if (searching() && r.k != SvRow::Action && !sv_match(r.name + " " + r.sub)) return;
        if (searching() && r.k == SvRow::Action && !sv_match(r.name)) return;
        svrows.push_back(mini::move(r));
        items.push_back({Item::Sv, (int)svrows.size() - 1, "", "sv", h});
    }
    void sv_heading(const char *t) { if (!searching()) items.push_back({Item::Heading, -1, t, "sv", 46}); }
    void sv_note(int kind, const mini::string &t) { sv.note = t, sv.note_kind = kind; items.push_back({Item::Note, 5 + (kind == 2), "", "sv", 56}); }

    static mini::string sv_fmt(long long v, long long scale, const mini::string &unit) {
        char b[48];
        if (scale > 1 && v % scale) SDL_snprintf(b, sizeof b, "%.2f", (double)v / scale);
        else SDL_snprintf(b, sizeof b, "%lld", v / scale);
        return mini::string(b) + unit;
    }
    void sv_num(const char *key, const mini::string &name, const mini::string &sub, const mini::string &detail, long long cur, long long lo, long long hi,
                long long step, mini::function<void(long long)> set, const mini::string &unit = "", long long scale = 1, bool on = true, bool changed = false) {
        SvRow r;
        r.k = SvRow::Num, r.key = key, r.name = name, r.sub = sub, r.on = on, r.changed = changed;
        r.value = sv_fmt(cur, scale, unit);
        r.detail = detail + (detail.empty() ? "" : " ") + "Range: " + sv_fmt(lo, scale, unit) + " to " + sv_fmt(hi, scale, unit) + ".";
        r.step = [cur, lo, hi, step, set](int dir, int rep) {
            long long mult = rep > 30 ? 10 : rep > 12 ? 4 : 1;
            if (hi - lo > 5000 && rep > 30) mult = 100;
            long long nv = cur + dir * step * mult;
            nv = nv < lo ? lo : nv > hi ? hi : nv;
            if (nv != cur) set(nv);
        };
        mini::string title = name;
        r.accept = [this, cur, lo, hi, scale, set, title, unit] {
            mini::string body = "A whole number from " + sv_fmt(lo, scale, unit) + " to " + sv_fmt(hi, scale, unit) + ".";
            sv_edit(title, body, "", sv_fmt(cur, scale, ""), [lo, hi, scale, set](const mini::string &t, mini::string *err) {
                char *end = nullptr;
                double v = SDL_strtod(t.c_str(), &end);
                if (t.empty() || end == t.c_str() || *end || v != SDL_floor(v) || v * scale < lo || v * scale > hi) {
                    *err = "Enter a whole number from " + sv_fmt(lo, scale, "") + " to " + sv_fmt(hi, scale, "") + ".";
                    return false;
                }
                set((long long)SDL_round(v * scale));
                return true;
            });
        };
        if (on) sv_add(mini::move(r));
        else { r.step = nullptr, r.accept = nullptr; sv_add(mini::move(r)); }
    }
    void sv_choice(const char *key, const mini::string &name, const mini::string &sub, const mini::string &detail, const mini::vector<mini::string> &labels,
                   int cur, mini::function<void(int)> set, bool on = true, bool changed = false) {
        SvRow r;
        r.k = SvRow::Choice, r.key = key, r.name = name, r.sub = sub, r.detail = detail, r.on = on, r.changed = changed;
        r.value = cur >= 0 && cur < (int)labels.size() ? labels[cur] : mini::string("Other");
        int n = (int)labels.size();
        if (on) {
            r.step = [cur, n, set](int dir, int) {
                int c = cur < 0 ? (dir > 0 ? 0 : n - 1) : cur + dir;
                if (c >= 0 && c < n && c != cur) set(c);
            };
            r.accept = [cur, n, set] { if (n > 0) set(cur < 0 ? 0 : (cur + 1) % n); };
        }
        sv_add(mini::move(r));
    }
    void sv_toggle(const char *key, const mini::string &name, const mini::string &sub, const mini::string &detail, bool cur, mini::function<void(bool)> set) {
        SvRow r;
        r.k = SvRow::Toggle, r.key = key, r.name = name, r.sub = sub, r.detail = detail, r.cur = cur, r.value = cur ? "On" : "Off";
        r.step = [cur, set](int dir, int rep) { if (!rep && (dir > 0) != cur) set(dir > 0); };
        r.accept = [cur, set] { set(!cur); };
        sv_add(mini::move(r), 62);
    }
    void sv_link(const char *key, const mini::string &name, const mini::string &sub, const mini::string &value, const mini::string &detail, mini::function<void()> go,
                 bool pick = false, bool on = true) {
        SvRow r;
        r.k = pick ? SvRow::Pick : SvRow::Link, r.key = key, r.name = name, r.sub = sub, r.value = value, r.detail = detail, r.on = on;
        if (on) r.accept = mini::move(go);
        sv_add(mini::move(r));
    }
    void sv_action(const char *key, const mini::string &name, const mini::string &value, const mini::string &detail, mini::function<void()> go,
                   bool on = true, bool accent = false, bool danger = false) {
        SvRow r;
        r.k = SvRow::Action, r.key = key, r.name = name, r.value = value, r.detail = detail, r.on = on, r.accent = accent, r.danger = danger;
        if (on) r.accept = mini::move(go);
        sv_add(mini::move(r), 62);
    }

    void sv_edit(const mini::string &title, const mini::string &body, const mini::string &hint, const mini::string &init,
                 mini::function<bool(const mini::string &, mini::string *)> fn) {
        modal = Modal();
        modal.kind = Modal::Edit;
        modal.setting = -1;
        modal.title = title, modal.body = body, modal.hint = hint, modal.buf = init;
        modal.on_text = mini::move(fn);
        modal.open_t = (float)now;
        SDL_StartTextInput(win);
    }

    // ---- state changes
    void sv_page(SvPage p, const mini::string &want = "") {
        sv.page = p;
        sv.want_key = want;
        if (p == SP_Slots) sv.scanned = false;
        query[TAB_SAVES].clear();
        set_sfield(false);
        scroll[tab] = scroll_to[tab] = 0;
        focus[tab] = 0;
        build_items();
        clamp_focus();
        frect_valid = false;
        follow = true;
    }
    void sv_refresh() { build_items(); clamp_focus(); follow = true; }
    void sv_edited(int cat = -1) {
        sv.dirty = true;
        if (cat >= 0) sv.pouch_dirty[cat] = true;
        sv_refresh();
    }

    void sv_scan() {
        mini::string p = sv_profile();
        sv.slots = save::list_slots(p);
        sv.journal = save::journal_pending(p);
        sv.scanned = true;
    }

    void sv_open(int k) {
        if (k < 0 || k >= (int)sv.slots.size() || !sv_guard()) return;
        const save::SlotInfo &s = sv.slots[k];
        if (!s.valid) { message("This save cannot be edited", s.note + ". Start the game, load this save and save once, then it can be edited here."); return; }
        mini::string bytes, why;
        if (!save::read_file(s.progress, &bytes)) { message("This save cannot be opened", "The file could not be read."); return; }
        if (!sv.file.load(bytes, &why)) { message("This save cannot be edited", why); return; }
        sv.orig = bytes, sv.slot = k, sv.dirty = false;
        save::read_stats(sv.file, &sv.stats);
        sv.stats0 = sv.stats;
        for (int c = 0; c < save::C_COUNT; c++) {
            sv.pouch_dirty[c] = false;
            sv.pouch_ok[c] = sv.file.read_pouch((save::Cat)c, &sv.pouch[c], &sv.pouch_why[c]);
        }
        sv_page(SP_Main);
    }
    void sv_discard() {
        const save::SlotInfo *s = sv_slot();
        if (!s) return;
        int k = sv.slot;
        sv.dirty = false;
        sv_open(k);
    }
    void sv_close() {
        auto leave = [this] { sv.dirty = false; sv.slot = -1; sv_page(SP_Slots); };
        if (sv.dirty) {
            confirm("Leave without saving?", "The changes you made to this save are not saved yet.", "Leave", true, leave);
            modal.cancel = "Keep editing";
        } else leave();
    }

    void sv_save() {
        const save::SlotInfo *s = sv_slot();
        if (!s || !sv.dirty || !sv_guard()) return;
        mini::string cur, why, err, bp;
        if (!save::read_file(s->progress, &cur) || cur != sv.orig) {
            message("This save has changed", "The save on disk is not the one you opened (the game may have saved since). Nothing was written. Choose Discard changes, then open it again.");
            return;
        }
        save::Save out = sv.file;
        save::write_stats(out, sv.stats);
        for (int c = 0; c < save::C_COUNT; c++)
            if (sv.pouch_dirty[c] && sv.pouch_ok[c] && out.write_pouch(sv.pouch[c]) < 0) {
                message("Nothing was saved", "One of the item lists does not fit in the save. Remove an item you added and try again.");
                return;
            }
        save::Save chk;
        if (!chk.load(out.data, &why)) { message("Nothing was saved", "The edited save did not pass the final check, so your save is untouched."); return; }
        if (!save::make_backup(*s, sv_backup_dir(), &bp, &err)) { message("Nothing was saved", err); return; }
        if (!save::write_file_atomic(s->progress, out.data, &err)) { message("The save could not be written", err + " Your earlier save is untouched."); return; }
        sv.file = out, sv.orig = out.data, sv.dirty = false, sv.stats0 = sv.stats;
        for (int c = 0; c < save::C_COUNT; c++) sv.pouch_dirty[c] = false;
        flash("Saved. The earlier save is kept in backups");
        sv_refresh();
    }

    void sv_restore(const save::BackupInfo &b) {
        const save::SlotInfo *s = sv_slot();
        if (!s || !sv_guard()) return;
        mini::string label = b.label, path = b.path;
        confirm("Restore this backup?", "The save from " + label + " goes back into " + s->label + ". The save as it is now is backed up first.", "Restore", false, [this, path] {
            const save::SlotInfo *s2 = sv_slot();
            if (!s2 || !sv_guard()) return;
            mini::string bytes, err, bp;
            if (!save::read_file(path, &bytes)) { message("Nothing was restored", "The backup could not be read."); return; }
            save::Save chk;
            if (!chk.load(bytes, &err)) { message("Nothing was restored", "That backup is not a save this editor can read."); return; }
            if (!save::make_backup(*s2, sv_backup_dir(), &bp, &err)) { message("Nothing was restored", err); return; }
            if (!save::write_file_atomic(s2->progress, bytes, &err)) { message("Nothing was restored", err); return; }
            flash("Backup restored");
            sv_discard();
        });
    }

    bool sv_back() {   // false: let B leave the tab as usual
        switch (sv.page) {
        case SP_Slots: return false;
        case SP_Main: sv_close(); return true;
        case SP_Cat: sv_page(SP_Main, "cat:" + mini::to_string((int)sv.cat)); return true;
        case SP_Item: sv_page(SP_Cat, "entry:" + mini::to_string(sv.entry)); return true;
        case SP_Pick:
            if (sv.pick == 1) sv_page(SP_Cat, "add"); else sv_page(SP_Item, sv.pick == 3 ? "recipe:" + mini::to_string(sv.recipe) : sv.pick == 2 ? mini::string("fuse") : mini::string("id"));
            return true;
        case SP_Backups: sv_page(SP_Main, "backups"); return true;
        }
        return false;
    }

    // ---- building the pages
    mini::string sv_focus_key() const {
        if (tab != TAB_SAVES || items.empty() || focus[tab] >= (int)items.size() || items[focus[tab]].kind != Item::Sv) return "";
        int i = items[focus[tab]].idx;
        return i < (int)svrows.size() ? svrows[i].key : mini::string();
    }

    void sv_build_items() {
        svrows.clear();
        sv.note.clear(), sv.note_kind = 0;
        smatch = 0;
        for (int t = 0; t < TAB_COUNT; t++) sother[t] = 0;
        if (!sv.scanned && sv.page == SP_Slots) sv_scan();
        switch (sv.page) {
        case SP_Slots: sv_build_slots(); break;
        case SP_Main: sv_build_main(); break;
        case SP_Cat: sv_build_cat(); break;
        case SP_Item: sv_build_item(); break;
        case SP_Pick: sv_build_pick(); break;
        case SP_Backups: sv_build_backups(); break;
        }
        int rows = 0;
        for (const Item &it : items) rows += it.kind == Item::Sv;
        if (searching()) {
            smatch = rows;
            if (!rows) items.push_back({Item::Note, 7, "", "sv", 84});
        }
        if (!sv.want_key.empty()) {
            for (int k = 0; k < (int)items.size(); k++)
                if (items[k].kind == Item::Sv && svrows[items[k].idx].key == sv.want_key) { focus[tab] = k; break; }
            sv.want_key.clear();
        }
    }

    void sv_build_slots() {
        if (sv.journal)
            sv_note(2, "The game stopped in the middle of saving last time. Start the game once and let it finish before editing a save here.");
        sv_heading("Save slots");
        if (sv.slots.empty() && !searching()) {
            sv_note(1, "No saves yet. Play the game and save once, then your saves show up here. Saves are looked for in " + join(sv_profile(), "save"));
        }
        for (int k = 0; k < (int)sv.slots.size(); k++) {
            const save::SlotInfo &s = sv.slots[k];
            SvRow r;
            r.k = SvRow::Slot, r.key = "slot:" + mini::to_string(k), r.name = s.label + (s.autosave ? "  (autosave)" : "");
            r.sub = s.valid ? (s.when.empty() ? mini::string("Ready to edit") : s.when) : s.note;
            r.value = s.valid ? "Edit" : "Not editable";
            r.on = s.valid;
            r.detail = s.valid ? "Opens this save so you can change it. Nothing is written until you choose Save changes, and a backup is made first."
                               : s.note + ". Start the game, load this save and save once, and it can be edited here.";
            if (s.valid) r.accept = [this, k] { sv_open(k); };
            sv_add(mini::move(r));
        }
        sv_heading("More");
        if (!searching()) sv_note(1, "Save layout and item names: Marc Robledo's savegame editors (MIT license). See NOTICE-savegame-editor.md.");
        sv_action("folder", "Open the save folder", "", "Opens the folder the saves are in.", [this] { mini::string p = join(sv_profile(), "save"); SDL_CreateDirectory(p.c_str()); open_path(p); });
        sv_action("backupfolder", "Open the save editor backups", "", "The copies made before each save you write here.", [this] { mini::string p = sv_backup_dir(); SDL_CreateDirectory(p.c_str()); open_path(p); });
    }

    void sv_build_main() {
        const save::SlotInfo *si = sv_slot();
        if (!si) return;
        if (sv.dirty) sv_note(2, "You have changes that are not saved yet. Choose Save changes to write them.");
        sv_heading("This save");
        sv_action("save", "Save changes", sv.dirty ? "Backs up first" : "Nothing to save", "Writes your changes to this save. The save as it is now is copied to the backups folder first, and the result is checked before it replaces the file.",
                  [this] { sv_save(); }, sv.dirty, true);
        sv_action("discard", "Discard changes", "", "Throws away what you changed and reads the save again.", [this] { sv_discard(); }, sv.dirty);
        sv_action("backups", "Restore an earlier backup", "", "Lists the backups made before each save and puts one back.",
                  [this] { sv.backups = save::list_backups(*sv_slot(), sv_backup_dir()); if (sv.backups.empty()) flash("No backups for this slot yet"); else sv_page(SP_Backups); });
        sv_action("close", "Back to the save slots", "", "Closes this save. If you have unsaved changes it asks first.", [this] { sv_close(); });

        const save::Stats &st = sv.stats;
        sv_heading("Player");
        long long rup = st.rupees;
        sv_num("rupees", "Rupees", "How many rupees Link carries.", "", rup, 0, 999999, 1, [this](long long v) { sv.stats.rupees = (uint32_t)v; sv_edited(); }, "", 1, true, st.rupees != sv.stats0.rupees);
        sv_num("hearts", "Hearts", "Heart containers.", "Whole hearts, 4 to 160 quarter hearts shown as hearts. The game's own limit is 40 hearts; more may not display properly.", st.hearts, 4, 160, 4,
               [this](long long v) { sv.stats.hearts = (uint32_t)v; sv_edited(); }, "", 4, true, st.hearts != sv.stats0.hearts);
        {
            mini::vector<mini::string> labels;
            int cur = -1;
            for (int i = 0; i < save::kStaminaOptCount; i++) {
                labels.push_back(save::kStaminaOpts[i].label);
                if ((uint32_t)SDL_strtoll(save::kStaminaOpts[i].value, nullptr, 10) == st.stamina_bits) cur = i;
            }
            sv_choice("stamina", "Stamina", "The stamina wheel.", "Wheels of stamina. Unlimited never runs out.", labels, cur,
                      [this](int c) { sv.stats.stamina_bits = (uint32_t)SDL_strtoll(save::kStaminaOpts[c].value, nullptr, 10); sv_edited(); }, true, st.stamina_bits != sv.stats0.stamina_bits);
        }
        sv_num("battery", "Battery", "How much energy the Zonai battery holds.", "", (long long)st.battery, 3000, 48000, 1000,
               [this](long long v) { sv.stats.battery = (float)v; sv_edited(); }, "", 1, true, st.battery != sv.stats0.battery);
        sv_num("pony", "Pony points", "Points for the Lookout Landing stable.", "", st.pony, 0, 999999, 1, [this](long long v) { sv.stats.pony = (uint32_t)v; sv_edited(); }, "", 1, true, st.pony != sv.stats0.pony);
        sv_num("sword", "Weapon slots", "How many weapons can be carried.", "", st.sword, 9, 20, 1, [this](long long v) { sv.stats.sword = (uint32_t)v; sv_edited(); }, "", 1, true, st.sword != sv.stats0.sword);
        sv_num("bow", "Bow slots", "How many bows can be carried.", "", st.bow, 5, 14, 1, [this](long long v) { sv.stats.bow = (uint32_t)v; sv_edited(); }, "", 1, true, st.bow != sv.stats0.bow);
        sv_num("shield", "Shield slots", "How many shields can be carried.", "", st.shield, 4, 20, 1, [this](long long v) { sv.stats.shield = (uint32_t)v; sv_edited(); }, "", 1, true, st.shield != sv.stats0.shield);
        {
            SvRow r;
            r.k = SvRow::Link, r.key = "playtime", r.name = "Play time", r.sub = "How long this save has been played (it cannot be changed).", r.value = save::playtime_text(st.playtime), r.on = false;
            r.detail = "Shown for reference only.";
            sv_add(mini::move(r));
        }
        sv_heading("Abilities");
        for (int a = 0; a < save::ability_count(); a++) {
            char key[24];
            SDL_snprintf(key, sizeof key, "ability:%d", a);
            bool have = sv.file.ability(a);
            sv_toggle(key, save::kAbilityNames[a], have ? "Link has this ability." : "Link does not have this ability.",
                      "Turns this ability on or off in the save. It is shown in the game's ability wheel the next time the save loads.", have,
                      [this, a](bool on) { if (sv.file.set_ability(a, on)) sv_edited(); });
        }
        sv_heading("Items");
        for (int c = 0; c < save::C_COUNT; c++) {
            save::Cat cat = (save::Cat)c;
            char key[24];
            SDL_snprintf(key, sizeof key, "cat:%d", c);
            const save::Pouch &p = sv.pouch[c];
            mini::string sub = sv.pouch_ok[c] ? (p.cap ? num(p.items.size()) + " of " + num(p.cap) + " places used" : mini::string("Empty")) : sv.pouch_why[c];
            sv_link(key, save::cat_title(cat), sub, sv.pouch_ok[c] ? "Open" : "Unavailable",
                    c == save::C_HORSE ? "Look at your horses and change their name, mane, saddle, reins, bond and stats. Horses cannot be added or removed here."
                                       : "Open the list, change an item or add and remove them.",
                    [this, cat] { sv.cat = cat; sv_page(SP_Cat); }, false, sv.pouch_ok[c]);
        }
    }

    // ---- categories and items
    save::Entry *sv_ent() { return sv.entry >= 0 && sv.entry < (int)sv.pouch[sv.cat].items.size() ? &sv.pouch[sv.cat].items[sv.entry] : nullptr; }
    save::Val &sv_val(save::Entry &e, const char *prop) { return e.v[save::field_index(sv.cat, prop)]; }
    static bool sv_equip(save::Cat c) { return c == save::C_WEAPON || c == save::C_BOW || c == save::C_SHIELD; }
    static bool sv_qty(save::Cat c) { return c == save::C_ARROW || c == save::C_MATERIAL || c == save::C_FOOD || c == save::C_DEVICE || c == save::C_KEY; }

    mini::string sv_opt_label(save::Cat c, const char *prop, int64_t hashv) {
        save::OptList ol = save::options(c, prop);
        for (int i = 0; i < ol.n; i++) if (save::hash(ol.o[i].value) == (uint32_t)hashv) return ol.o[i].label;
        return "Other";
    }
    mini::string sv_summary(save::Cat c, const save::Entry &e) {
        auto V = [&](const char *p) -> const save::Val & { return e.v[save::field_index(c, p)]; };
        mini::string s;
        if (sv_equip(c)) {
            s = "Durability " + num(V("durability").i);
            if (V("modifier").i != (int64_t)save::hash("None")) s += "  \xC2\xB7  " + sv_opt_label(c, "modifier", V("modifier").i);
            if (c != save::C_BOW && !V("fuseId").s.empty()) s += "  \xC2\xB7  fused with " + mini::string(save::item_name(V("fuseId").s.c_str()));
        } else if (c == save::C_ARMOR) {
            if (V("dyeColor").i != (int64_t)save::hash("None")) s = "Dye: " + sv_opt_label(c, "dyeColor", V("dyeColor").i);
            else s = "Not dyed";
        } else if (c == save::C_FOOD) {
            s = "\xC3\x97" + num(V("quantity").i);
            if (V("effect").i != (int64_t)save::hash("None")) s += "  \xC2\xB7  " + sv_opt_label(c, "effect", V("effect").i);
        } else if (c == save::C_KEY) {
            s = save::key_countable(e.v[0].s.c_str()) ? "\xC3\x97" + num(V("quantity").i) : mini::string("One");
        } else if (c == save::C_HORSE) {
            s = "Bond " + sv_fmt((long long)V("bond").f, 1, "%");
        } else s = "\xC3\x97" + num(V("quantity").i);
        return s;
    }

    void sv_build_cat() {
        save::Cat c = sv.cat;
        const save::Pouch &p = sv.pouch[c];
        if (!sv.pouch_ok[c]) { sv_note(2, sv.pouch_why[c]); return; }
        if (c != save::C_HORSE) {
            bool full = p.full();
            sv_action("add", "Add an item", full ? "Full" : "", full ? "This list is full. Remove an item first." : "Pick a new item to put in this list.",
                      [this] { sv.pick = 1; sv_page(SP_Pick); }, !full, true);
        }
        sv_heading(save::cat_title(c));
        if (p.items.empty() && !searching()) sv_note(1, "Nothing in this list.");
        for (int i = 0; i < (int)p.items.size(); i++) {
            char key[24];
            SDL_snprintf(key, sizeof key, "entry:%d", i);
            sv_link(key, save::item_label(p.items[i], c), sv_summary(c, p.items[i]), "Edit", "Open this item to change it.", [this, i] { sv.entry = i; sv_page(SP_Item); });
        }
    }

    void sv_setv(const char *prop, long long v) {
        save::Entry *e = sv_ent();
        if (!e) return;
        sv_val(*e, prop).i = v;
        save::normalize(sv.cat, *e, prop);
        sv_edited(sv.cat);
    }
    void sv_set_enum(const char *prop, const char *value) {
        save::Entry *e = sv_ent();
        if (!e) return;
        sv_val(*e, prop).i = save::hash(value);
        save::normalize(sv.cat, *e, prop);
        sv_edited(sv.cat);
    }
    void sv_enum_row(const char *key, const char *prop, const mini::string &name, const mini::string &sub, const mini::string &detail, bool on = true) {
        save::Entry *e = sv_ent();
        save::OptList ol = save::options(sv.cat, prop);
        if (!e || !ol.n) return;
        mini::vector<mini::string> labels;
        int cur = -1;
        uint32_t hv = (uint32_t)sv_val(*e, prop).i;
        for (int i = 0; i < ol.n; i++) { labels.push_back(ol.o[i].label); if (save::hash(ol.o[i].value) == hv) cur = i; }
        sv_choice(key, name, sub, detail, labels, cur, [this, prop, ol](int c) { sv_set_enum(prop, ol.o[c].value); }, on);
    }
    void sv_change_id(const char *id) {
        save::Entry *e = sv_ent();
        if (!e) return;
        e->v[0].s = id;
        save::normalize(sv.cat, *e, "");
        if (save::fix_flags(sv.file, sv.cat, *e)) flash("Also set what the game needs for this item");
        sv_edited(sv.cat);
    }

    void sv_build_item() {
        save::Cat c = sv.cat;
        save::Entry *e = sv_ent();
        if (!e) return;
        const char *id = e->v[0].s.c_str();
        sv_heading("Item");
        if (c != save::C_HORSE)
            sv_link("id", "Item", "Pick a different item.", save::item_name(id), "Replaces this item with another one from the list. Its values are kept where they still fit.", [this] { sv.pick = 0; sv_page(SP_Pick); }, true);
        if (sv_equip(c)) {
            sv_num("durability", "Durability", "How much it can still take.", "", sv_val(*e, "durability").i, 1, save::max_durability(*e), 1, [this](long long v) { sv_setv("durability", v); });
            sv_enum_row("modifier", "modifier", "Bonus", "What this one does extra.", "Weapons, bows and shields can carry a bonus such as extra attack, durability or a longer reach.");
            if (sv_val(*e, "modifier").i != (int64_t)save::hash("None"))
                sv_num("modvalue", "Bonus amount", "How strong the bonus is.", "", sv_val(*e, "modifierValue").i, 1, 2100000000, 1, [this](long long v) { sv_setv("modifierValue", v); });
            if (c != save::C_BOW) {
                mini::string fid = sv_val(*e, "fuseId").s;
                sv_link("fuse", "Fused with", "What is fused on it.", fid.empty() ? mini::string("Nothing") : mini::string(save::item_name(fid.c_str())), "Pick what is fused on this item, or nothing.",
                        [this] { sv.pick = 2; sv_page(SP_Pick); }, true);
                if (!fid.empty()) {
                    long long fmx = save::fuse_durability(fid.c_str());
                    long long cur = sv_val(*e, "fuseDurability").i;
                    sv_num("fusedur", "Fused durability", "How much the fused part can still take.", "", cur, 1, fmx > cur ? fmx : cur, 1, [this](long long v) { sv_setv("fuseDurability", v); });
                }
            }
            sv_heading("Quick fixes");
            sv_action("restore", "Restore durability", "", "Sets the durability back to full.", [this] { if (save::restore_durability(*sv_ent())) sv_edited(sv.cat); }, save::can_restore(*e));
            sv_action("infinite", "Make it unbreakable", "", "Gives it the highest durability bonus, so it practically never breaks.", [this] { if (save::set_infinite(*sv_ent())) sv_edited(sv.cat); }, save::can_infinite(*e));
            sv_action("pristine", "Make it new again", "", "Turns a worn-out version back into the original weapon.", [this] { if (save::restore_pristine(*sv_ent())) sv_edited(sv.cat); }, save::can_pristine(*e));
        } else if (c == save::C_ARMOR) {
            if (save::armor_dyeable(id)) sv_enum_row("dye", "dyeColor", "Dye", "The colour of this armor.", "Dyed armor changes colour in the game.");
            const char *up = save::armor_upgrade(id);
            sv_action("upgrade", "Upgrade one level", up ? mini::string(save::item_name(up)) : mini::string("Fully upgraded"),
                      "Turns this armor into its next upgrade level, like a visit to a Great Fairy.", [this, up] { if (up) { sv_change_id(up); } }, up != nullptr);
        } else if (sv_qty(c)) {
            bool countable = c != save::C_KEY || save::key_countable(id);
            if (c == save::C_FOOD) {
                sv_num("quantity", "Amount", "How many are carried.", "", sv_val(*e, "quantity").i, 1, save::max_quantity(id), 1, [this](long long v) { sv_setv("quantity", v); });
                sv_num("hearts", "Hearts restored", "In quarter hearts.", "Four quarter hearts make one heart. A very large number heals fully.", sv_val(*e, "heartsHeal").i, 0, 160, 1, [this](long long v) { sv_setv("heartsHeal", v); });
                sv_enum_row("effect", "effect", "Effect", "The extra effect of this dish.", "The effect that lasts for a while after eating.");
                bool has = sv_val(*e, "effect").i != (int64_t)save::hash("None");
                if (has) {
                    sv_num("level", "Effect strength", "How strong the effect is.", "", sv_val(*e, "effectMultiplier").i, 0, 999, 1, [this](long long v) { sv_setv("effectMultiplier", v); });
                    sv_num("time", "Effect time", "How long it lasts.", "In seconds.", sv_val(*e, "effectTime").i, 0, 99999, 10, [this](long long v) { sv_setv("effectTime", v); }, " s");
                }
                sv_num("price", "Selling price", "What shops pay for it.", "", sv_val(*e, "price").i, 0, 9999999, 1, [this](long long v) { sv_setv("price", v); });
                for (int k = 0; k < 5; k++) {
                    char prop[16], key[16];
                    SDL_snprintf(prop, sizeof prop, "recipe%d", k);
                    SDL_snprintf(key, sizeof key, "recipe:%d", k);
                    mini::string ing = sv_val(*e, prop).s;
                    sv_link(key, "Ingredient " + num(k + 1), "What this dish was cooked from.", ing.empty() ? mini::string("None") : mini::string(save::item_name(ing.c_str())), "Pick an ingredient, or none.", [this, k] { sv.pick = 3, sv.recipe = k; sv_page(SP_Pick); }, true);
                }
            } else if (countable) {
                sv_num("quantity", "Amount", "How many are carried.", "", sv_val(*e, "quantity").i, 1, save::max_quantity(id), 1, [this](long long v) { sv_setv("quantity", v); });
            } else {
                SvRow r;
                r.k = SvRow::Link, r.key = "quantity", r.name = "Amount", r.sub = "This item is carried once.", r.value = "One", r.on = false;
                sv_add(mini::move(r));
            }
        } else if (c == save::C_HORSE) {
            SvRow r;
            r.k = SvRow::Link, r.key = "hname", r.name = "Name", r.sub = "Up to 9 letters.", r.value = sv_val(*e, "name").s.empty() ? mini::string("Unnamed") : sv_val(*e, "name").s;
            r.detail = "Press Enter to rename this horse.";
            r.accept = [this] {
                save::Entry *h = sv_ent();
                if (!h) return;
                sv_edit("Horse name", "Up to 9 letters.", "", sv_val(*h, "name").s, [this](const mini::string &t, mini::string *err) {
                    int n = 0;
                    for (size_t i = 0; i < t.size(); i++) n += ((unsigned char)t[i] & 0xC0) != 0x80;
                    if (n > 9) { *err = "A horse name can be up to 9 letters."; return false; }
                    save::Entry *h2 = sv_ent();
                    if (!h2) return true;
                    sv_val(*h2, "name").s = t;
                    sv_edited(sv.cat);
                    return true;
                });
            };
            sv_add(mini::move(r));
            sv_enum_row("mane", "mane", "Mane", "", "");
            sv_enum_row("saddles", "saddles", "Saddle", "", "");
            sv_enum_row("reins", "reins", "Reins", "", "");
            {
                float f = sv_val(*e, "bond").f;
                sv_num("bond", "Bond", "How well the horse knows Link.", "In percent.", (long long)f, 0, 100, 1, [this](long long v) { sv_val(*sv_ent(), "bond").f = (float)v; sv_edited(sv.cat); }, "%");
            }
            sv_num("strength", "Strength", "How hard the horse is to calm.", "", sv_val(*e, "statsStrength").i, 100, 350, 10, [this](long long v) { sv_setv("statsStrength", v); });
            for (int k = 0; k < 3; k++) {
                const char *prop = k == 0 ? "statsSpeed" : k == 1 ? "statsStamina" : "statsPull";
                const char *nm = k == 0 ? "Speed" : k == 1 ? "Stamina" : "Pull";
                mini::vector<mini::string> labels;
                mini::vector<long long> vals;
                if (k == 1) { for (int s = 2; s <= 5; s++) labels.push_back(num(s) + " stars"), vals.push_back(s); labels.push_back("Unlimited"), vals.push_back(0); }
                else for (int s = 1; s <= 4; s++) labels.push_back(num(s + 1) + " stars"), vals.push_back(s);
                int cur = -1;
                for (int i = 0; i < (int)vals.size(); i++) if (vals[i] == sv_val(*e, prop).i) cur = i;
                sv_choice(k == 0 ? "speed" : k == 1 ? "stamina" : "pull", nm, "", "", labels, cur, [this, prop, vals](int i) { sv_setv(prop, vals[i]); });
            }
        }
        if (c != save::C_HORSE) {
            sv_heading("This item");
            bool full = sv.pouch[c].full();
            sv_action("dup", "Make a copy", full ? "List is full" : "", "Adds another one just like this to the list.", [this] {
                save::Pouch &p = sv.pouch[sv.cat];
                if (p.full() || !sv_ent()) return;
                save::Entry cp = *sv_ent();
                p.items.push_back(cp);
                sv.entry = (int)p.items.size() - 1;
                flash("Copied. This is the new one");
                sv_edited(sv.cat);
            }, !full);
            sv_action("remove", "Remove this item", "", "Takes it out of the list.", [this] {
                save::Pouch &p = sv.pouch[sv.cat];
                if (!sv_ent()) return;
                mini::string nm = sv_entry_title();
                confirm("Remove " + nm + "?", "It is taken out of the list. You can still leave without saving to undo it.", "Remove", true, [this] {
                    save::Pouch &q = sv.pouch[sv.cat];
                    if (sv.entry < 0 || sv.entry >= (int)q.items.size()) return;
                    q.items.erase(q.items.begin() + sv.entry);
                    sv.pouch_dirty[sv.cat] = sv.dirty = true;
                    sv_page(SP_Cat);
                });
            }, true, false, true);
        }
    }

    // ---- picking an item from a list (the tab's search filters it)
    void sv_build_pick() {
        save::Cat c = sv.cat;
        save::Entry *e = sv_ent();
        mini::vector<mini::pair<mini::string, mini::string>> list;   // id, name
        mini::string cur;
        if (sv.pick == 2) {
            list.push_back({"", "Nothing"});
            save::OptList fo = save::fusion_options();
            for (int i = 0; i < fo.n; i++) list.push_back({fo.o[i].value, fo.o[i].label});
            if (e) cur = sv_val(*e, "fuseId").s;
        } else if (sv.pick == 3) {
            list.push_back({"", "None"});
            save::IdList ids = save::cat_ids(save::C_MATERIAL);
            for (int i = 0; i < ids.n; i++) list.push_back({ids.ids[i], save::item_name(ids.ids[i])});
            char prop[16];
            SDL_snprintf(prop, sizeof prop, "recipe%d", sv.recipe);
            if (e) cur = sv_val(*e, prop).s;
        } else {
            save::IdList ids = save::cat_ids(c);
            for (int i = 0; i < ids.n; i++) list.push_back({ids.ids[i], save::item_name(ids.ids[i])});
            if (sv.pick == 0 && e) cur = e->v[0].s;
        }
        sv_heading(sv.pick == 1 ? "Add which item?" : sv.pick == 2 ? "Fuse with" : sv.pick == 3 ? "Ingredient" : "Change to");
        int shown = 0;
        for (const auto &it : list) {
            if (searching() && !sv_match(it.second + " " + it.first)) continue;
            SvRow r;
            r.k = SvRow::Pick, r.key = "pick:" + it.first, r.name = it.second;
            bool isc = it.first == cur && sv.pick != 1;
            r.value = isc ? "Current" : "Choose";
            r.accent = isc;
            r.detail = "Press Enter to choose this.";
            mini::string id = it.first;
            int kind = sv.pick, rec = sv.recipe;
            r.accept = [this, id, kind, rec] { sv_picked(kind, rec, id); };
            svrows.push_back(mini::move(r));
            items.push_back({Item::Sv, (int)svrows.size() - 1, "", "sv", 56});
            if (++shown >= 1500) break;
        }
        (void)shown;
    }

    void sv_picked(int kind, int rec, const mini::string &id) {
        save::Cat c = sv.cat;
        if (kind == 1) {   // add
            save::Pouch &p = sv.pouch[c];
            if (p.full()) { flash("That list is full"); return; }
            save::Entry ne = save::make_entry(c, id.c_str());
            if (save::fix_flags(sv.file, c, ne)) flash("Added, and set what the game needs for it");
            p.items.push_back(ne);
            sv.entry = (int)p.items.size() - 1;
            if (c == save::C_ARROW) save::fix_arrow_equip(sv.file);
            sv.pouch_dirty[c] = sv.dirty = true;
            sv_page(SP_Item, "id");
            return;
        }
        save::Entry *e = sv_ent();
        if (!e) { sv_page(SP_Cat); return; }
        if (kind == 0) {
            sv_change_id(id.c_str());
            sv_page(SP_Item, "id");
        } else if (kind == 2) {
            sv_val(*e, "fuseId").s = id;
            if (id.empty()) sv_val(*e, "fuseDurability").i = 0;
            else sv_val(*e, "fuseDurability").i = save::fuse_durability(id.c_str());
            save::normalize(c, *e, "fuseId");
            sv.pouch_dirty[c] = sv.dirty = true;
            sv_page(SP_Item, "fuse");
        } else {
            char prop[16];
            SDL_snprintf(prop, sizeof prop, "recipe%d", rec);
            sv_val(*e, prop).s = id;
            sv.pouch_dirty[c] = sv.dirty = true;
            char key[16];
            SDL_snprintf(key, sizeof key, "recipe:%d", rec);
            sv_page(SP_Item, key);
        }
    }

    void sv_build_backups() {
        sv_heading("Earlier saves");
        for (int i = 0; i < (int)sv.backups.size(); i++) {
            char key[24];
            SDL_snprintf(key, sizeof key, "backup:%d", i);
            const save::BackupInfo &b = sv.backups[i];
            SvRow r;
            r.k = SvRow::Slot, r.key = key, r.name = b.label, r.sub = "Saved before an edit or restore", r.value = "Restore";
            r.detail = "Puts this save back. The save as it is now is backed up first.";
            r.accept = [this, i] { if (i < (int)sv.backups.size()) sv_restore(sv.backups[i]); };
            sv_add(mini::move(r));
        }
    }

    // ---- input
    void sv_step(const Item &it, int dir, int repeat) {
        if (it.idx < 0 || it.idx >= (int)svrows.size()) return;
        SvRow &r = svrows[it.idx];
        if (r.on && r.step) { auto f = r.step; f(dir, repeat); }
    }
    void sv_accept(int i) {
        if (i < 0 || i >= (int)svrows.size()) return;
        SvRow &r = svrows[i];
        if (r.on && r.accept) { auto f = r.accept; f(); }
    }
    void sv_hints(mini::vector<Hint> &h, const Item &it) {
        const SvRow *r = it.idx >= 0 && it.idx < (int)svrows.size() ? &svrows[it.idx] : nullptr;
        if (r && r->on && (r->k == SvRow::Num || r->k == SvRow::Choice)) h.push_back({G_Change, "Change", A_Right});
        if (r && r->on) h.push_back({G_Accept, r->k == SvRow::Num ? "Type" : r->k == SvRow::Choice ? "Next" : r->k == SvRow::Toggle ? "Toggle" : r->k == SvRow::Action ? "Do it" : r->k == SvRow::Pick && sv.page == SP_Pick ? "Choose" : "Open", A_Accept});
        h.push_back({G_Back, searching() ? "To search" : sv.page == SP_Slots ? "Back" : sv.page == SP_Main ? "Close save" : "Back", A_Back});
    }

    // ---- drawing
    void sv_draw(Item &it, int k, bool foc, bool live, float lx0, float rx0, float rx1, float cx0, float cx1, float y0, float y1, float ly0, float ly1) {
        if (it.idx < 0 || it.idx >= (int)svrows.size()) return;
        SvRow &r = svrows[it.idx];
        ImVec2 a = {rx0, y0}, b = {rx1, y1};
        bool hov = live && hovered(a, b) && my >= ly0 && my < ly1;
        float fade = r.on ? 1.0f : 0.5f;
        if (foc) {
            ImVec2 fa = {frect.x, frect.y}, fb = {frect.x + frect.z, frect.y + frect.w};
            d.rect(fa, fb, pal::focus, d.px(8));
            d.rect({fa.x, fa.y + d.px(14)}, {fa.x + d.px(3), fb.y - d.px(14)}, pal::teal, d.px(1.5f));
        } else if (hov) d.rect(a, b, mix(pal::bg, pal::focus, 0.5f), d.px(8));
        int idx = it.idx, kk = k;
        bool simple = r.k == SvRow::Slot || r.k == SvRow::Link || r.k == SvRow::Pick || r.k == SvRow::Action || r.k == SvRow::Toggle;
        if (live) hit({rx0, mini::max(y0, ly0)}, {rx1, mini::min(y1, ly1)}, kk, [this, kk, idx, simple] { focus[tab] = kk; if (simple) sv_accept(idx); });
        float cy = (y0 + y1) / 2;
        float tx = lx0 + d.px(6);
        if (r.changed) d.dl->AddCircleFilled({lx0 - d.px(6), cy}, d.px(3), pal::teal, 12);
        // the control on the right
        float right = cx1;
        if (r.k == SvRow::Toggle) {
            float tw = d.px(46), th = d.px(26);
            ImVec2 sa = {cx1 - tw, cy - th / 2}, sb = {cx1, cy + th / 2};
            float &kn = knob[2000000 + idx];
            float to = r.cur ? 1.0f : 0.0f;
            if (!knob.count(-2000001 - idx) || snap) kn = to, knob[-2000001 - idx] = 1;
            kn = ease(kn * 100, to * 100, 18) / 100;
            d.rect(sa, sb, mix(pal::line, pal::teal, kn), th / 2);
            d.dl->AddCircleFilled({sa.x + th / 2 + (tw - th) * kn, cy}, th / 2 - d.px(3.5f), mix(pal::dim, pal::ink, kn), 24);
            right = sa.x - d.px(16);
        } else if (r.k == SvRow::Num || r.k == SvRow::Choice) {
            float bw = d.px(34);
            ImVec2 la = {cx0, cy - d.px(18)}, lb = {cx0 + bw, cy + d.px(18)}, ra = {cx1 - bw, cy - d.px(18)}, rb = {cx1, cy + d.px(18)};
            bool lh = live && r.on && hovered(la, lb), rh = live && r.on && hovered(ra, rb);
            if (lh) d.rect(la, lb, pal::raised, d.px(6));
            if (rh) d.rect(ra, rb, pal::raised, d.px(6));
            d.chevron({la.x + bw / 2, cy}, d.px(5.5f), r.on ? (lh ? pal::teal : pal::dim) : alpha(pal::faint, 0.4f), 2);
            d.chevron({ra.x + bw / 2, cy}, d.px(5.5f), r.on ? (rh ? pal::teal : pal::dim) : alpha(pal::faint, 0.4f), 0);
            float fs = d.fs(16);
            ImVec2 vs = d.measure(d.semi, fs, r.value);
            float mw = cx1 - cx0 - bw * 2 - d.px(8);
            float vw = mini::min(vs.x, mw);
            ImVec2 vp = {cx0 + (cx1 - cx0) / 2 - vw / 2, cy - vs.y / 2};
            bool vh = live && r.on && hovered({cx0 + bw, cy - d.px(18)}, {cx1 - bw, cy + d.px(18)});
            d.text_fit(d.semi, fs, vp, alpha(r.changed || vh ? pal::teal : pal::text, fade), r.value, mw);
            if (live && r.on) {
                hit(la, lb, kk, [this, kk, idx] { focus[tab] = kk; if (idx < (int)svrows.size() && svrows[idx].step) { auto f = svrows[idx].step; f(-1, 0); } });
                hit(ra, rb, kk, [this, kk, idx] { focus[tab] = kk; if (idx < (int)svrows.size() && svrows[idx].step) { auto f = svrows[idx].step; f(1, 0); } });
                hit({cx0 + bw, cy - d.px(18)}, {cx1 - bw, cy + d.px(18)}, kk, [this, kk, idx] { focus[tab] = kk; sv_accept(idx); });
            }
            right = cx0 - d.px(10);
        } else if (!r.value.empty()) {
            float fs = d.fs(14.5f);
            ImVec2 vs = d.measure(d.semi, fs, r.value);
            float chev = (r.k == SvRow::Action) ? 0 : d.px(18);
            float vw = mini::min(vs.x, cx1 - cx0);
            ImU32 vc = r.accent ? pal::teal : r.k == SvRow::Action ? pal::dim : (foc || hov) ? pal::teal : pal::dim;
            d.text_fit(d.semi, fs, {cx1 - chev - vw, cy - vs.y / 2}, alpha(vc, fade), r.value, vw);
            if (chev > 0 && r.on) d.chevron({cx1 - d.px(5), cy}, d.px(5), alpha(foc || hov ? pal::teal : pal::dim, fade), 0);
            right = cx1 - chev - vw - d.px(16);
        } else right = cx1;
        // name and what it is
        float maxw = right - tx - d.px(8);
        float ny, sy;
        bool two = !r.sub.empty() && r.k != SvRow::Action;
        ImVec2 ns = d.measure(d.semi, d.fs(17.5f), "Ag");
        if (two) ny = cy - ns.y - d.px(2), sy = cy + d.px(3); else ny = cy - ns.y / 2, sy = 0;
        ImU32 nc = r.danger ? pal::gold : r.accent && r.on ? pal::teal : foc ? pal::text : pal::body;
        search_marks(d.semi, d.fs(17.5f), {tx, ny}, r.name, maxw);
        d.text_fit(d.semi, d.fs(17.5f), {tx, ny}, alpha(nc, fade), r.name, maxw);
        if (two) d.text_fit(d.reg, d.fs(14), {tx, sy}, alpha(r.changed ? pal::teal : pal::dim, fade), r.sub, maxw);
    }

    void sv_detail(const SvRow &r, float x, float y, float w, float y1) {
        mini::string up = sv_crumb();
        d.text_spaced(d.semi, d.fs(12), {x, y}, pal::faint, up, d.px(1.5f));
        y += d.px(28);
        y += d.text(d.semi, d.fs(27), {x, y}, pal::text, r.name, w) + d.px(10);
        float bx = x;
        if (!r.value.empty() && r.k != SvRow::Action) {
            d.text(d.semi, d.fs(19), {x, y}, r.on ? pal::teal : pal::dim, r.value);
            y += d.px(34);
        }
        bx = x;
        if (r.changed) badge_flow(bx, y, x, w, "Changed", pal::teal, pal::tealSoft);
        if (!r.on && r.k != SvRow::Slot && r.key != "playtime") badge_flow(bx, y, x, w, "Not available now", pal::dim, pal::raised);
        if (bx > x) y += d.px(40);
        if (!r.sub.empty()) y = section(x, y, "WHAT IT IS", r.sub, w);
        if (!r.detail.empty()) y = section(x, y, "DETAILS", r.detail, w);
        if (sv.page == SP_Main || sv.page == SP_Slots) {
            if (sv.journal && sv.page == SP_Slots) y = section(x, y, "NOTE", "The game stopped in the middle of saving last time. Start the game once and let it finish before editing a save here.", w, pal::gold);
        }
        if (sv.dirty && sv.page != SP_Slots) y = section(x, y, "UNSAVED CHANGES", "Choose Save changes on the first page of this save to write them. A copy of the save as it is now is made first.", w, pal::gold);
        (void)y1;
    }
