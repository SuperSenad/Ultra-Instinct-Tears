    // ================================================================ [UIT 0475] the Saves tab
    // Pick a save slot, then change rupees, hearts, stamina, abilities and items. The save is read into memory when a slot is
    // opened; nothing is written until "Save changes", which first copies the save to backups\save-editor and checks that
    // the file on disk is still the one that was opened. Refused while the game runs (this launcher's game, or any
    // UltraInstinctTears.exe). The file format work is in saveedit.cpp; this is only the page. Included inside struct App.
    // [UIT 0581] An open save has a strip of sections (LT / RT), items are boxes with the game's own pictures (gamepics.cpp,
    // read from the player's game files), dyes are swatches, and one button saves from every page (Menu, F5, Ctrl+S).
    struct SvRow {
        enum K { Slot, Num, Choice, Toggle, Link, Action, Pick, Grid } k = Link;
        mini::string key, name, sub, value, detail;
        long long cur = 0;                  // Toggle: 0 / 1
        bool on = true, changed = false, accent = false, danger = false;
        mini::function<void(int, int)> step;   // direction, key repeat count (Num, Choice, Toggle)
        mini::function<void()> accept;
        // [UIT 0581] a picture (and a small one: what is fused on it); Grid: a row of boxes, svcells[first .. first + count)
        mini::string pic, pic2;
        int first = 0, count = 0;
        int swatch = -1;                    // a dye: which one of the list (0: not dyed)
        bool plus = false;                  // the "add" box
    };
    enum SvPage { SP_Slots, SP_Main, SP_Cat, SP_Item, SP_Pick, SP_Backups };
    struct SvState {
        SvPage page = SP_Slots;
        int sec = 0;                        // [UIT 0581] SP_Main: 0 player, 1 abilities, 2 this save
        View3 view;                         // [UIT 0582] how the model is turned
        bool on_link = true;                // worn by Link, or the piece alone
        int col = 0, cols = 5;              // the box of a Grid row that has the focus, and how many fit in a row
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
    mini::vector<SvRow> svrows, svcells;
    GamePics pics;
    ArmorView armor;                        // [UIT 0582] the armor as a model
    bool svturn = false;                    // the mouse holds it
    ImVec2 sv3a, sv3b;                      // where it is drawn
    double sv3at = -10;                     // when it was last drawn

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
        case SP_Main: return sv_slot() && !sv_slot()->when.empty() ? "Saved " + sv_slot()->when : mini::string("Nothing is written until you save.");
        case SP_Cat: {
            const save::Pouch &p = sv.pouch[sv.cat];
            return mini::string(save::cat_title(sv.cat)) + (p.cap ? ": " + num(p.items.size()) + " of " + num(p.cap) + " places used" : mini::string());
        }
        case SP_Item: return mini::string(save::cat_title(sv.cat)) + "  >  " + sv_entry_title();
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
    // [UIT 0581] boxes: sv_cell adds one, sv_cells_end puts them in rows. h: the height of a row, cols: 0 = as many as fit
    void sv_cell(SvRow c) {
        if (searching() && (c.plus || !sv_match(c.name + " " + c.sub + " " + c.value))) return;
        svcells.push_back(mini::move(c));
    }
    void sv_cells_end(size_t from, float h, int cols = 0) {
        if (!cols) cols = sv.cols;
        for (size_t i = from; i < svcells.size(); i += cols) {
            SvRow r;
            r.k = SvRow::Grid, r.first = (int)i, r.count = (int)mini::min(svcells.size() - i, (size_t)cols);
            svrows.push_back(mini::move(r));
            items.push_back({Item::Sv, (int)svrows.size() - 1, "", "sv", h});
        }
    }
    // the row with the focus, or the box of it that has the focus
    SvRow *sv_row(int i) {
        if (i < 0 || i >= (int)svrows.size()) return nullptr;
        SvRow &r = svrows[i];
        if (r.k != SvRow::Grid) return &r;
        int c = r.first + mini::clamp(sv.col, 0, r.count - 1);
        return c >= 0 && c < (int)svcells.size() ? &svcells[c] : nullptr;
    }
    // The name of an item's picture: the item's own, without the endings of copies that look the same.
    static mini::string sv_pic(const char *id) {
        mini::string p = id;
        for (const char *e : {"_NoBurned", "_TemporaryOwnedByNpc", "_OwnedByNpc", "_Event"}) {
            size_t n = strlen(e);
            if (p.size() > n && !strcmp(p.c_str() + p.size() - n, e)) { p.resize(p.size() - n); break; }
        }
        return p;
    }
    // an armor piece in one of the dyes ("" / "None": as it comes)
    static mini::string sv_dyed(const char *id, const char *dye) { return dye && *dye && strcmp(dye, "None") ? mini::string(id) + "_" + dye : mini::string(id); }
    static const char *sv_dye_of(const save::Entry &e) {
        save::OptList ol = save::options(save::C_ARMOR, "dyeColor");
        uint32_t h = (uint32_t)e.v[save::field_index(save::C_ARMOR, "dyeColor")].i;
        for (int i = 0; i < ol.n; i++) if (save::hash(ol.o[i].value) == h) return ol.o[i].value;
        return "None";
    }
    mini::string sv_entry_pic(save::Cat c, const save::Entry &e) const {
        const char *id = e.v[0].s.c_str();
        if (c == save::C_HORSE) return "";
        if (!strcmp(id, "Obj_Battery_Get")) {   // the battery has one for each size
            char b[40];
            SDL_snprintf(b, sizeof b, "Obj_Battery_Get_Capacity%02d", mini::clamp((int)(sv.stats.battery / 1000), 3, 48));
            return b;
        }
        return c == save::C_ARMOR && save::armor_dyeable(id) ? sv_dyed(id, sv_dye_of(e)) : sv_pic(id);
    }

    // ---- [UIT 0581] the sections of an open save
    struct SvSec { const char *name; int main, cat; };
    static const SvSec *sv_secs(int *n) {
        static const SvSec t[] = {{"Player", 0, -1}, {"Abilities", 1, -1}, {"Weapons", -1, save::C_WEAPON}, {"Bows", -1, save::C_BOW}, {"Shields", -1, save::C_SHIELD},
                                  {"Armor", -1, save::C_ARMOR}, {"Arrows", -1, save::C_ARROW}, {"Materials", -1, save::C_MATERIAL}, {"Food", -1, save::C_FOOD},
                                  {"Devices", -1, save::C_DEVICE}, {"Key items", -1, save::C_KEY}, {"Horses", -1, save::C_HORSE}, {"This save", 2, -1}};
        *n = (int)(sizeof t / sizeof *t);
        return t;
    }
    bool sv_is_open() const { return tab == TAB_SAVES && sv.page != SP_Slots && sv.slot >= 0; }
    int sv_sec() const {
        int n;
        const SvSec *t = sv_secs(&n);
        for (int i = 0; i < n; i++)
            if (sv.page == SP_Main ? t[i].main == sv.sec : sv.page == SP_Backups ? t[i].main == 2 : t[i].cat == (int)sv.cat) return i;
        return 0;
    }
    void sv_go(int i, const mini::string &want = "") {
        int n;
        const SvSec *t = sv_secs(&n);
        i = (i % n + n) % n;
        if (t[i].main >= 0) { sv.sec = t[i].main; sv_page(SP_Main, want); }
        else { sv.cat = (save::Cat)t[i].cat; sv_page(SP_Cat, want); }
    }
    void sv_save_now() {
        if (!sv.dirty) { flash("Nothing to save yet"); return; }
        sv_save();
    }

    // [UIT 0581] the pieces of one armor set share the number of their first level: Armor_001_Head, Armor_001_Upper ...
    static mini::string sv_set(const char *id) {
        const char *b = save::armor_base(id);
        mini::string s = b && *b ? b : id;
        size_t u = s.find('_');
        size_t v = u == mini::string::npos ? u : s.find('_', u + 1);
        return v == mini::string::npos ? s : s.substr(0, v);
    }
    int sv_set_count(const char *id) const {   // the pieces of this set in the list that can be dyed
        int n = 0;
        mini::string s = sv_set(id);
        for (const save::Entry &e : sv.pouch[save::C_ARMOR].items) n += save::armor_dyeable(e.v[0].s.c_str()) && sv_set(e.v[0].s.c_str()) == s;
        return n;
    }
    void sv_dye_set() {   // the dye of the swatch with the focus, else the one this piece has, on the whole set
        save::Entry *e = sv_ent();
        if (sv.page != SP_Item || sv.cat != save::C_ARMOR || !e || !save::armor_dyeable(e->v[0].s.c_str())) return;
        mini::string id = e->v[0].s;
        save::OptList ol = save::options(save::C_ARMOR, "dyeColor");
        const char *dye = sv_dye_of(*e);
        const SvRow *f = items.empty() || items[focus[tab]].kind != Item::Sv ? nullptr : sv_row(items[focus[tab]].idx);
        if (f && f->swatch >= 0 && f->swatch < ol.n) dye = ol.o[f->swatch].value;
        const char *label = dye;
        for (int i = 0; i < ol.n; i++) if (!strcmp(ol.o[i].value, dye)) label = ol.o[i].label;
        mini::string set = sv_set(id.c_str());
        int n = 0, ch = 0;
        for (save::Entry &x : sv.pouch[save::C_ARMOR].items) {
            const char *xid = x.v[0].s.c_str();
            if (!save::armor_dyeable(xid) || sv_set(xid) != set) continue;
            n++;
            save::Val &v = x.v[save::field_index(save::C_ARMOR, "dyeColor")];
            if ((uint32_t)v.i == save::hash(dye)) continue;
            v.i = save::hash(dye);
            save::normalize(save::C_ARMOR, x, "dyeColor");
            ch++;
        }
        flash(!ch ? mini::string("The whole set already has this color") : (n == 1 ? mini::string("This piece is the only one of its set here: ") : plural(n, "piece", "pieces") + " of this set: ") + label);
        if (ch) sv_edited(save::C_ARMOR);
    }
    // ---- [UIT 0582] the model of an armor piece
    static int sv_slot_of(const char *id) { return strstr(id, "_Head") ? 0 : strstr(id, "_Upper") ? 1 : strstr(id, "_Lower") ? 2 : -1; }
    static int sv_dye_index(const char *dye) {
        save::OptList ol = save::options(save::C_ARMOR, "dyeColor");
        for (int i = 0; i < ol.n; i++) if (!strcmp(ol.o[i].value, dye)) return i;
        return 0;
    }
    // this piece in this dye, and with "on Link" what else of its set is carried, on him
    mini::vector<Wear3> sv_wear(const char *id, int dye) {
        mini::vector<Wear3> w;
        w.push_back({id, save::armor_dyeable(id) ? dye : 0});
        int slot = sv_slot_of(id);
        if (!sv.on_link || slot < 0) return w;
        bool has[3] = {};
        has[slot] = true;
        mini::string set = sv_set(id);
        for (const save::Entry &e : sv.pouch[save::C_ARMOR].items) {
            const char *x = e.v[0].s.c_str();
            int s = sv_slot_of(x);
            if (s < 0 || has[s] || sv_set(x) != set) continue;
            has[s] = true;
            w.push_back({x, save::armor_dyeable(x) ? sv_dye_index(sv_dye_of(e)) : 0});
        }
        if (!has[0]) w.push_back({kHair3, 0});
        w.push_back({kLink3, 0}), w.push_back({kHand3, 0});
        return w;
    }
    bool sv_model_shown() const { return sv_is_open() && now - sv3at < 0.2 && modal.kind == Modal::None; }
    void sv_turn(float dx, float dy) {   // pixels
        sv.view.yaw += dx * 0.011f / d.s;
        sv.view.pitch = mini::clamp(sv.view.pitch + dy * 0.008f / d.s, -1.2f, 1.2f);
        if (sv.view.yaw > 6.2831853f) sv.view.yaw -= 6.2831853f; else if (sv.view.yaw < -6.2831853f) sv.view.yaw += 6.2831853f;
    }
    void sv_stick(float x, float y) {
        if (!sv_model_shown()) return;
        auto dead = [](float v) { float a = mini::fabs(v); return a < 0.18f ? 0.0f : (v < 0 ? -1.0f : 1.0f) * (a - 0.18f) / 0.82f; };
        x = dead(x), y = dead(y);
        if (x == 0 && y == 0) return;
        dev = Device::Gamepad;
        sv_turn(x * 290 * d.s * (float)dt, y * 190 * d.s * (float)dt);
    }
    bool sv_wheel(float n) {   // over the model: closer
        if (!sv_model_shown() || !hovered(sv3a, sv3b)) return false;
        sv.view.zoom = mini::clamp(sv.view.zoom * (n > 0 ? 1.12f : 1 / 1.12f), 1.0f, 4.0f);
        return true;
    }
    void sv_link_toggle() { sv.on_link = !sv.on_link, sv.view.zoom = 1; }
    // Draws the model in a box; false: there is none (then the picture is shown).
    bool sv_model(const mini::vector<Wear3> &w, ImVec2 a, ImVec2 b) {
        float m = d.px(8);
        armor.want(w, sv.view, (int)(b.x - a.x - m * 2), (int)(b.y - a.y - m * 2 - d.px(18)), now);
        ArmorView::State s = armor.state();
        SDL_Texture *t = armor.frame(ren);
        if (s == ArmorView::Off || s == ArmorView::Missing) return false;
        sv3a = a, sv3b = b, sv3at = now;
        d.rect(a, b, mix(pal::panel, pal::raised, 0.75f), d.px(10));
        if (t) d.dl->AddImage((ImTextureID)(intptr_t)t, {mini::floor(a.x + m), mini::floor(a.y + m)}, {mini::floor(a.x + m) + armor.tw, mini::floor(a.y + m) + armor.th});
        bool live = modal.kind == Modal::None, pad_dev = dev == Device::Gamepad;
        if (live) hit(a, b, -1, [this] { svturn = true; });
        // alone / on Link
        mini::string l = sv.on_link ? "On Link" : "This piece";
        float fs = d.fs(13.5f), gw = pad_dev ? d.px(24) + d.px(6) : 0;
        ImVec2 ts = d.measure(d.semi, fs, l);
        ImVec2 ba = {b.x - ts.x - gw - d.px(30), a.y + d.px(10)}, bb = {b.x - d.px(10), a.y + d.px(40)};
        bool hov = live && hovered(ba, bb);
        d.rect(ba, bb, hov ? pal::focus : alpha(pal::panel, 0.85f), d.px(15));
        d.outline(ba, bb, hov ? pal::teal : pal::line, d.px(15), d.px(1));
        float cy = (ba.y + bb.y) / 2, tx = ba.x + d.px(10);
        if (pad_dev) { stick_glyph(tx, cy), tx += gw; }
        d.text(d.semi, fs, {tx, cy - ts.y / 2}, pal::body, l);
        if (live) hit(ba, bb, -1, [this] { sv_link_toggle(); });
        mini::string how = pad_dev ? "Right stick turns it, press it to switch" : "Drag to turn, wheel to zoom";
        ImVec2 hs = d.measure(d.reg, d.fs(13), how);
        d.text(d.reg, d.fs(13), {(a.x + b.x - hs.x) / 2, b.y - hs.y - d.px(8)}, alpha(pal::faint, 0.95f), how);
        return true;
    }
    void stick_glyph(float x, float cy) {   // the right stick, pressed
        float r = d.px(12);
        d.dl->AddCircleFilled({x + r, cy}, r, pal::raised, 28), d.dl->AddCircle({x + r, cy}, r, alpha(pal::faint, 0.9f), 28, d.px(1.25f));
        ImVec2 s = d.measure(d.semi, d.fs(11.5f), "R");
        d.text(d.semi, d.fs(11.5f), {x + r - s.x / 2, cy - s.y / 2}, pal::body, "R");
    }

    bool sv_can_add() const { return sv.page == SP_Cat && sv.cat != save::C_HORSE && sv.pouch_ok[sv.cat] && !sv.pouch[sv.cat].full(); }
    // The buttons of an open save, before the usual ones (App::handle). True: done.
    bool sv_key(const Action &a) {
        if (!sv_is_open()) return false;
        switch (a.a) {
        case A_PagePrev: case A_PageNext:
            if (sv.page == SP_Pick) return false;   // a long list: page through it
            sv_go(sv_sec() + (a.a == A_PageNext ? 1 : -1));
            return true;
        case A_Play: sv_save_now(); return true;
        case A_Grab:
            if (sv_can_add()) { sv.pick = 1; sv_page(SP_Pick); }
            else if (sv.page == SP_Item && sv.cat == save::C_ARMOR) sv_link_toggle();
            else if (sv.page == SP_Cat && sv.pouch_ok[sv.cat] && sv.cat != save::C_HORSE) flash("This list is full. Remove an item first");
            return true;
        case A_Reset: sv_dye_set(); return true;
        default: return false;
        }
    }
    void sv_page_rows(int dir) {   // the long lists: three rows of boxes at a time
        for (int k = 0; k < 3; k++) move_focus(dir, false);
    }
    // Leaving the launcher with changes that are not written: asked once.
    bool sv_ask_quit() {
        if (!sv.dirty || sv.slot < 0) return false;
        confirm("Quit without saving?", "The changes you made to this save (" + sv_slot_name() + ") are not saved yet.", "Quit", true, [this] { quit = true; });
        modal.cancel = "Keep editing";
        return true;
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
        sv.want_key = want, sv.col = 0;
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
        if (sv.slot != k) sv.sec = 0;
        sv.orig = bytes, sv.slot = k, sv.dirty = false;
        save::read_stats(sv.file, &sv.stats);
        sv.stats0 = sv.stats;
        for (int c = 0; c < save::C_COUNT; c++) {
            sv.pouch_dirty[c] = false;
            sv.pouch_ok[c] = sv.file.read_pouch((save::Cat)c, &sv.pouch[c], &sv.pouch_why[c]);
        }
        {   // [UIT 0581]
            mini::string r = romfs_path();
            if (r.empty()) r = join(dir, "data/romfs");
            pics.start(r);
#ifdef _WIN32
            const char *exe = "uit-meshcodec.exe";
#else
            const char *exe = "uit-meshcodec";
#endif
            mini::string t = join(dir, exe);
            const char *base = SDL_GetBasePath();
            if (!file_exists(t) && base) t = mini::string(base) + exe;
            armor.log = join(join(dir, "logs"), "armor-viewer.txt");
            armor.start(file_exists(t) ? r : mini::string(), t);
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
        case SP_Cat: sv_close(); return true;   // [UIT 0581] a section, like the player page
        case SP_Item: sv_page(SP_Cat, "entry:" + mini::to_string(sv.entry)); return true;
        case SP_Pick:
            if (sv.pick == 1) sv_page(SP_Cat, "add"); else sv_page(SP_Item, sv.pick == 3 ? "recipe:" + mini::to_string(sv.recipe) : sv.pick == 2 ? mini::string("fuse") : mini::string("id"));
            return true;
        case SP_Backups: sv.sec = 2; sv_page(SP_Main, "backups"); return true;
        }
        return false;
    }

    // ---- building the pages
    mini::string sv_focus_key() const {
        if (tab != TAB_SAVES || items.empty() || focus[tab] >= (int)items.size() || items[focus[tab]].kind != Item::Sv) return "";
        const SvRow *r = const_cast<App *>(this)->sv_row(items[focus[tab]].idx);
        return r ? r->key : mini::string();
    }

    bool sv_focus(const mini::string &key) {   // the row or box with this key
        for (int k = 0; k < (int)items.size(); k++) {
            if (items[k].kind != Item::Sv) continue;
            const SvRow &r = svrows[items[k].idx];
            if (r.k != SvRow::Grid) { if (r.key == key) { focus[tab] = k; return true; } continue; }
            for (int c = 0; c < r.count; c++) if (svcells[r.first + c].key == key) { focus[tab] = k, sv.col = c; return true; }
        }
        return false;
    }

    void sv_build_items() {
        svrows.clear(), svcells.clear();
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
        for (const Item &it : items) rows += it.kind == Item::Sv ? svrows[it.idx].k == SvRow::Grid ? svrows[it.idx].count : 1 : 0;
        if (searching()) {
            smatch = rows;
            if (!rows) items.push_back({Item::Note, 7, "", "sv", 84});
        }
        if (!sv.want_key.empty()) {
            sv_focus(sv.want_key);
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
        // [UIT 0581] one section at a time; a search looks through all three
        const save::Stats &st = sv.stats;
        if (sv.sec == 0 || searching()) {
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
        }
        if (sv.sec == 1 || searching()) {
        sv_heading("Abilities");
        for (int a = 0; a < save::ability_count(); a++) {
            char key[24];
            SDL_snprintf(key, sizeof key, "ability:%d", a);
            bool have = sv.file.ability(a);
            sv_toggle(key, save::kAbilityNames[a], have ? "Link has this ability." : "Link does not have this ability.",
                      "Turns this ability on or off in the save. It is shown in the game's ability wheel the next time the save loads.", have,
                      [this, a](bool on) { if (sv.file.set_ability(a, on)) sv_edited(); });
        }
        }
        if (sv.sec == 2 || searching()) {
        sv_heading("This save");
        sv_action("save", "Save changes", sv.dirty ? "Backs up first" : "Nothing to save", "Writes your changes to this save. The save as it is now is copied to the backups folder first, and the result is checked before it replaces the file.",
                  [this] { sv_save(); }, sv.dirty, true);
        sv_action("discard", "Discard changes", "", "Throws away what you changed and reads the save again.", [this] { sv_discard(); }, sv.dirty);
        sv_action("backups", "Restore an earlier backup", "", "Lists the backups made before each save and puts one back.",
                  [this] { sv.backups = save::list_backups(*sv_slot(), sv_backup_dir()); if (sv.backups.empty()) flash("No backups for this slot yet"); else sv_page(SP_Backups); });
        sv_action("close", "Back to the save slots", "", "Closes this save. If you have unsaved changes it asks first.", [this] { sv_close(); });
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
        if (c == save::C_HORSE) {   // the game has no pictures of horses
            sv_heading(save::cat_title(c));
            if (p.items.empty() && !searching()) sv_note(1, "Nothing in this list.");
            for (int i = 0; i < (int)p.items.size(); i++) {
                char key[24];
                SDL_snprintf(key, sizeof key, "entry:%d", i);
                sv_link(key, save::item_label(p.items[i], c), sv_summary(c, p.items[i]), "Edit", "Change the name, mane, saddle, reins, bond and stats of this horse. Horses cannot be added or removed here.",
                        [this, i] { sv.entry = i; sv_page(SP_Item); });
            }
            return;
        }
        // [UIT 0581] boxes, like the game's own inventory
        size_t from = svcells.size();
        for (int i = 0; i < (int)p.items.size(); i++) {
            const save::Entry &e = p.items[i];
            char key[24];
            SDL_snprintf(key, sizeof key, "entry:%d", i);
            SvRow r;
            r.k = SvRow::Pick, r.key = key, r.name = save::item_label(e, c), r.sub = sv_summary(c, e), r.pic = sv_entry_pic(c, e);
            if (sv_equip(c)) {
                r.value = num(sv_vals(c, e, "durability").i);
                if (c != save::C_BOW) r.pic2 = sv_pic(sv_vals(c, e, "fuseId").s.c_str());
            } else if (sv_qty(c) && (c != save::C_KEY || save::key_countable(e.v[0].s.c_str()))) r.value = "\xC3\x97" + num(sv_vals(c, e, "quantity").i);
            r.detail = c == save::C_ARMOR ? "Open it to dye, upgrade or change it." : "Open it to change it.";
            r.accept = [this, i] { sv.entry = i; sv_page(SP_Item, sv.cat == save::C_ARMOR ? "dye" : ""); };
            sv_cell(mini::move(r));
        }
        if (!p.full()) {
            SvRow r;
            r.k = SvRow::Action, r.key = "add", r.name = "Add an item", r.plus = true, r.accent = true;
            r.detail = "Pick a new item to put in this list.";
            r.accept = [this] { sv.pick = 1; sv_page(SP_Pick); };
            sv_cell(mini::move(r));
        } else if (!searching()) sv_note(1, "This list is full. Remove an item to add another one.");
        sv_cells_end(from, 162);
    }
    static const save::Val &sv_vals(save::Cat c, const save::Entry &e, const char *prop) { return e.v[save::field_index(c, prop)]; }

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

    void sv_rowpic(const mini::string &pic) {   // a picture on the row just added
        if (!svrows.empty() && !items.empty() && items.back().kind == Item::Sv && svrows[items.back().idx].k != SvRow::Grid) svrows[items.back().idx].pic = pic;
    }
    // [UIT 0581] the dyes of the game as swatches; the panel shows this piece in the one with the focus
    void sv_build_dyes(const char *id, const save::Entry &e) {
        sv_heading("Dye");
        if (!save::armor_dyeable(id)) {
            SvRow r;
            r.k = SvRow::Link, r.key = "dye", r.name = "Cannot be dyed", r.sub = "The game has no dyed version of this piece.", r.on = false;
            sv_add(mini::move(r));
            return;
        }
        save::OptList ol = save::options(save::C_ARMOR, "dyeColor");
        const char *cur = sv_dye_of(e);
        size_t from = svcells.size();
        for (int i = 0; i < ol.n; i++) {
            SvRow r;
            char key[24];
            SDL_snprintf(key, sizeof key, "dye:%d", i);
            r.k = SvRow::Pick, r.key = key, r.name = ol.o[i].label, r.swatch = i, r.accent = !strcmp(ol.o[i].value, cur);
            r.pic = sv_dyed(id, ol.o[i].value);
            const char *v = ol.o[i].value;
            r.accept = [this, v] { sv_set_enum("dyeColor", v); };
            if (sv.want_key == "dye" && r.accent) sv.want_key = key;   // opened: on the dye it has
            sv_cell(mini::move(r));
        }
        sv_cells_end(from, 86, 8);
        int n = sv_set_count(id);
        sv_action("dyeset", "Dye whole set", n > 1 ? plural(n, "piece", "pieces") : mini::string("Only this piece is here"),
                  "Gives every piece of this set that you carry the dye this piece has.", [this] { sv_dye_set(); }, n > 1);
    }

    void sv_build_item() {
        save::Cat c = sv.cat;
        save::Entry *e = sv_ent();
        if (!e) return;
        const char *id = e->v[0].s.c_str();
        if (c == save::C_ARMOR) sv_build_dyes(id, *e);
        sv_heading("Item");
        if (c != save::C_HORSE)
            sv_link("id", "Item", "Pick a different item.", save::item_name(id), "Replaces this item with another one from the list. Its values are kept where they still fit.", [this] { sv.pick = 0; sv_page(SP_Pick); }, true), sv_rowpic(sv_entry_pic(c, *e));
        if (sv_equip(c)) {
            sv_num("durability", "Durability", "How much it can still take.", "", sv_val(*e, "durability").i, 1, save::max_durability(*e), 1, [this](long long v) { sv_setv("durability", v); });
            sv_enum_row("modifier", "modifier", "Bonus", "What this one does extra.", "Weapons, bows and shields can carry a bonus such as extra attack, durability or a longer reach.");
            if (sv_val(*e, "modifier").i != (int64_t)save::hash("None"))
                sv_num("modvalue", "Bonus amount", "How strong the bonus is.", "", sv_val(*e, "modifierValue").i, 1, 2100000000, 1, [this](long long v) { sv_setv("modifierValue", v); });
            if (c != save::C_BOW) {
                mini::string fid = sv_val(*e, "fuseId").s;
                sv_link("fuse", "Fused with", "What is fused on it.", fid.empty() ? mini::string("Nothing") : mini::string(save::item_name(fid.c_str())), "Pick what is fused on this item, or nothing.",
                        [this] { sv.pick = 2; sv_page(SP_Pick); }, true), sv_rowpic(sv_pic(fid.c_str()));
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
                    sv_link(key, "Ingredient " + num(k + 1), "What this dish was cooked from.", ing.empty() ? mini::string("None") : mini::string(save::item_name(ing.c_str())), "Pick an ingredient, or none.", [this, k] { sv.pick = 3, sv.recipe = k; sv_page(SP_Pick); }, true), sv_rowpic(sv_pic(ing.c_str()));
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
            r.detail = "Choose this to give the horse another name.";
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
        size_t from = svcells.size();
        for (const auto &it : list) {
            if (searching() && !sv_match(it.second + " " + it.first)) continue;
            SvRow r;
            r.k = SvRow::Pick, r.key = "pick:" + it.first, r.name = it.second;
            bool isc = it.first == cur && sv.pick != 1;
            r.accent = isc;
            size_t kind_end = sv.pick == 2 ? it.second.find(": ") : mini::string::npos;   // "Material: Ruby" fits a box better as "Ruby"
            if (kind_end != mini::string::npos) r.sub = it.second.substr(0, kind_end), r.name = it.second.substr(kind_end + 2);
            if (isc) r.sub = "This is the current one.";
            r.pic = sv_pic(it.first.c_str());
            r.detail = it.first.empty() ? "" : sv.pick == 1 ? "Adds this to the list." : "Puts this in its place.";
            if (isc && sv.want_key.empty()) sv.want_key = r.key;
            mini::string id = it.first;
            int kind = sv.pick, rec = sv.recipe;
            r.accept = [this, id, kind, rec] { sv_picked(kind, rec, id); };
            svcells.push_back(mini::move(r));   // (matched above, also by the item's own id)
            if (svcells.size() - from >= 1500) break;
        }
        sv_cells_end(from, 162);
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
        if (r.k == SvRow::Grid) {   // [UIT 0581] left / right: the next box, and on into the row above or below
            int c = mini::clamp(sv.col, 0, r.count - 1) + dir, f = focus[tab] + dir;
            if (c >= 0 && c < r.count) { sv.col = c; return; }
            if (f < 0 || f >= (int)items.size() || items[f].kind != Item::Sv || svrows[items[f].idx].k != SvRow::Grid) return;
            focus[tab] = f, follow = true;
            sv.col = dir > 0 ? 0 : svrows[items[f].idx].count - 1;
            return;
        }
        if (r.on && r.step) { auto f = r.step; f(dir, repeat); }
    }
    void sv_accept(int i) {
        SvRow *r = sv_row(i);
        if (r && r->on && r->accept) { auto f = r->accept; f(); }
    }
    void sv_hints(mini::vector<Hint> &h, const Item *it) {
        const SvRow *r = it && it->kind == Item::Sv ? sv_row(it->idx) : nullptr;
        bool open = sv_is_open();
        if (r && r->on && (r->k == SvRow::Num || r->k == SvRow::Choice)) h.push_back({G_Change, "Change", A_Right});
        if (r && r->on && r->accept)
            h.push_back({G_Accept, r->swatch >= 0 ? "Dye" : r->k == SvRow::Num ? "Type" : r->k == SvRow::Choice ? "Next" : r->k == SvRow::Toggle ? "Toggle" : r->plus ? "Add"
                                   : r->k == SvRow::Action ? "Do it" : r->k == SvRow::Pick && sv.page == SP_Pick ? "Choose" : "Open", A_Accept});
        if (sv.page == SP_Item && sv.cat == save::C_ARMOR && sv_ent() && save::armor_dyeable(sv_ent()->v[0].s.c_str())) h.push_back({G_Reset, "Dye whole set", A_Reset});
        if (open && sv_can_add()) h.push_back({G_Grab, "Add item", A_Grab});
        h.push_back({G_Back, searching() ? "To search" : sv.page == SP_Main || sv.page == SP_Cat ? "Close save" : "Back", A_Back});
        if (open) h.push_back({G_Page, sv.page == SP_Pick ? "Page" : "Section", A_PageNext});
        h.push_back({G_Search, "Search", A_Search});
        h.push_back({G_Play, open ? "Save changes" : "Play", A_Play});
    }

    // ---- drawing
    // [UIT 0581] An item's picture in a square. While it loads: nothing yet. No game files, or none for this item: its first letter.
    void sv_picture(const mini::string &pic, const mini::string &name, ImVec2 a, float size, float fade = 1) {
        GamePics::State st = GamePics::Off;
        double since = 0;
        SDL_Texture *t = pic.empty() ? nullptr : pics.get(ren, pic, &st, now, &since);
        if (t) {
            float in = snap ? 1.0f : (float)mini::clamp((now - since) / 0.15, 0.0, 1.0);
            d.dl->AddImage((ImTextureID)(intptr_t)t, a, {a.x + size, a.y + size}, {0, 0}, {1, 1}, IM_COL32(255, 255, 255, (int)(255 * in * fade)));
            return;
        }
        if (!pic.empty() && st == GamePics::Loading) return;
        mini::string l = name.substr(0, 1);
        float fs = d.fs(size / d.s * 0.42f);
        ImVec2 ts = d.measure(d.semi, fs, l);
        d.text(d.semi, fs, {a.x + (size - ts.x) / 2, a.y + (size - ts.y) / 2}, alpha(pal::faint, 0.55f * fade), l);
    }
    static ImU32 sv_dye_color(const char *v) {   // about the color the game's dye pots have (for the swatches only)
        static const struct { const char *n; ImU32 c; } t[] = {
            {"Blue", IM_COL32(38, 82, 178, 255)}, {"Red", IM_COL32(186, 40, 38, 255)}, {"Yellow", IM_COL32(230, 188, 38, 255)}, {"White", IM_COL32(236, 234, 226, 255)},
            {"Black", IM_COL32(38, 38, 42, 255)}, {"Purple", IM_COL32(112, 58, 150, 255)}, {"Green", IM_COL32(58, 130, 62, 255)}, {"LightBlue", IM_COL32(112, 188, 222, 255)},
            {"Navy", IM_COL32(32, 42, 92, 255)}, {"Orange", IM_COL32(224, 116, 34, 255)}, {"Pink", IM_COL32(232, 130, 168, 255)}, {"Crimson", IM_COL32(126, 22, 48, 255)},
            {"LightYellow", IM_COL32(240, 226, 138, 255)}, {"Brown", IM_COL32(112, 72, 42, 255)}, {"Gray", IM_COL32(132, 134, 136, 255)}};
        for (auto &x : t) if (!strcmp(x.n, v)) return x.c;
        return 0;
    }
    void sv_cell_rect(const SvRow &r, int c, float rx0, float rx1, float y0, float y1, ImVec2 *a, ImVec2 *b) const {
        int cols = r.count && svcells[r.first].swatch >= 0 ? 8 : sv.cols;
        float gap = d.px(8), w = (rx1 - rx0 + gap) / cols - gap;
        *a = {rx0 + c * (w + gap), y0}, *b = {a->x + w, y1 - gap};
    }
    ImVec4 sv_focus_rect(const Item &it, float rx0, float rx1, float y0, float y1) const {   // what the highlight moves to
        if (it.kind == Item::Sv && it.idx >= 0 && it.idx < (int)svrows.size() && svrows[it.idx].k == SvRow::Grid) {
            ImVec2 a, b;
            const SvRow &r = svrows[it.idx];
            sv_cell_rect(r, mini::clamp(sv.col, 0, r.count - 1), rx0, rx1, y0, y1, &a, &b);
            return {a.x, a.y, b.x - a.x, b.y - a.y};
        }
        return {rx0, y0, rx1 - rx0, y1 - y0};
    }
    void sv_draw_grid(const SvRow &row, int k, bool foc, bool live, float rx0, float rx1, float y0, float y1, float ly0, float ly1) {
        save::OptList dyes = save::options(save::C_ARMOR, "dyeColor");
        for (int c = 0; c < row.count; c++) {
            const SvRow &r = svcells[row.first + c];
            ImVec2 a, b;
            sv_cell_rect(row, c, rx0, rx1, y0, y1, &a, &b);
            bool f = foc && c == mini::clamp(sv.col, 0, row.count - 1);
            if (live) {
                hit({a.x, mini::max(a.y, ly0)}, {b.x, mini::min(b.y, ly1)}, k, [this, k, c] { focus[tab] = k, sv.col = c; sv_accept(items[k].idx); });
                hits.back().col = c;
            }
            float cx = (a.x + b.x) / 2;
            ImVec2 fa = {frect.x, frect.y}, fb = {frect.x + frect.z, frect.y + frect.w};
            if (r.swatch >= 0) {   // a dye
                if (f) d.rect(fa, fb, pal::focus, d.px(8)), d.outline(fa, fb, pal::teal, d.px(8), d.px(1.5f));
                ImVec2 o = {cx, a.y + d.px(29)};
                float rr = d.px(18);
                ImU32 col = r.swatch < dyes.n ? sv_dye_color(dyes.o[r.swatch].value) : 0;
                if (col) d.dl->AddCircleFilled(o, rr, col, 40), d.dl->AddCircle(o, rr, alpha(pal::text, 0.22f), 40, d.px(1));
                else {   // as it comes: an empty ring with a stroke through it
                    d.dl->AddCircle(o, rr, pal::dim, 40, d.px(1.5f));
                    d.dl->AddLine({o.x - rr * 0.68f, o.y + rr * 0.68f}, {o.x + rr * 0.68f, o.y - rr * 0.68f}, pal::dim, d.px(1.5f));
                }
                if (r.accent) d.dl->AddCircle(o, rr + d.px(4), pal::teal, 40, d.px(2));
                float fs = d.fs(12.5f);
                ImVec2 ts = d.measure(d.reg, fs, r.name);
                float w = mini::min(ts.x, b.x - a.x - d.px(6));
                d.text_fit(d.reg, fs, {cx - w / 2, b.y - d.px(6) - ts.y}, f || r.accent ? pal::text : pal::dim, r.name, w + 1);
                continue;
            }
            d.rect(a, b, pal::panel, d.px(9));
            if (f) d.rect(fa, fb, pal::focus, d.px(9)), d.outline(fa, fb, pal::teal, d.px(9), d.px(2));
            else d.outline(a, b, r.accent && !r.plus ? alpha(pal::teal, 0.7f) : pal::line, d.px(9), d.px(1));
            float ps = d.px(92), px0 = cx - ps / 2, py0 = a.y + d.px(8);
            if (r.plus) {
                float l = d.px(15), t = d.px(1.5f), py = py0 + ps / 2;
                d.rect({cx - l, py - t}, {cx + l, py + t}, pal::teal), d.rect({cx - t, py - l}, {cx + t, py + l}, pal::teal);
            } else sv_picture(r.pic, r.name, {px0, py0}, ps);
            if (!r.pic2.empty()) sv_picture(r.pic2, "", {b.x - d.px(46), a.y + d.px(4)}, d.px(42));
            if (!r.value.empty()) {   // how many / how much it can still take
                float fs = d.fs(13);
                ImVec2 ts = d.measure(d.semi, fs, r.value);
                ImVec2 ba = {b.x - ts.x - d.px(18), py0 + ps - ts.y - d.px(2)}, bb = {b.x - d.px(6), py0 + ps + d.px(2)};
                d.rect(ba, bb, alpha(pal::bg, 0.82f), d.px(6));
                d.text(d.semi, fs, {ba.x + d.px(6), ba.y + d.px(2)}, pal::text, r.value);
            }
            // the name: two lines
            float fs = d.fs(13.5f), nw = b.x - a.x - d.px(16), ny = py0 + ps + d.px(8);
            float lh = d.measure(d.semi, fs, "Ag").y;
            ImU32 nc = r.plus ? pal::teal : f ? pal::text : pal::body;
            auto line = [&](const mini::string &t, float ly) {
                float w = mini::min(d.measure(d.semi, fs, t).x, nw);
                d.text_fit(d.semi, fs, {cx - w / 2, ly}, nc, t, w + 1);
            };
            size_t cut = mini::string::npos;
            if (d.measure(d.semi, fs, r.name).x > nw)
                for (size_t i = r.name.size(); i-- > 1 && cut == mini::string::npos;)
                    if (r.name[i] == ' ' && d.measure(d.semi, fs, r.name.substr(0, i)).x <= nw) cut = i;
            if (cut == mini::string::npos) line(r.name, ny + lh / 2);
            else line(r.name.substr(0, cut), ny), line(r.name.substr(cut + 1), ny + lh);
        }
    }
    // [UIT 0581] above an open save: its sections, and the button that writes it
    float sv_strip(float x0, float x1, float y, bool live) {
        int n, cur = sv_sec();
        const SvSec *t = sv_secs(&n);
        float h = d.px(40), fs = d.fs(15), cy = y + h / 2;
        bool lit = sv.page != SP_Pick;
        // LT before the first section and RT after the last one, as LB / RB around the tabs
        bool pad_dev = dev == Device::Gamepad;
        const char *kn[2] = {pad_dev ? "LT" : "PgUp", pad_dev ? "RT" : "PgDn"};
        auto key_w = [&](int k) { return mini::max(d.measure(d.semi, d.fs(12.5f), kn[k]).x + d.px(14), d.px(24)); };
        auto key = [&](int k, float kx) {
            float w = key_w(k);
            ImVec2 a = {kx, cy - d.px(13)}, b = {kx + w, cy + d.px(11)};
            d.rect(a, b, pal::raised, d.px(5));
            d.outline(a, b, alpha(pal::faint, 0.9f), d.px(5));
            ImVec2 ts = d.measure(d.semi, d.fs(12.5f), kn[k]);
            d.text(d.semi, d.fs(12.5f), {kx + (w - ts.x) / 2, (a.y + b.y - ts.y) / 2}, pal::body, kn[k]);
            if (live) hit(a, b, -1, [this, k] { sv_go(sv_sec() + (k ? 1 : -1)); });
        };
        float gw = key_w(0) + key_w(1) + d.px(12), tw = 0;
        for (int i = 0; i < n; i++) tw += d.measure(d.semi, fs, t[i].name).x;
        float pad = mini::min(d.px(15), (x1 - x0 - gw - tw) / (n * 2)), x = x0;
        if (lit) key(0, x);
        x += key_w(0) + d.px(4);
        d.rect({x0 - d.px(16), y + h - 1}, {x1, y + h}, pal::line);
        for (int i = 0; i < n; i++) {
            float w = d.measure(d.semi, fs, t[i].name).x;
            ImVec2 a = {x, y}, b = {x + w + pad * 2, y + h};
            bool ok = t[i].cat < 0 || sv.pouch_ok[t[i].cat], hov = live && hovered(a, b);
            if (hov && i != cur) d.rect(a, {b.x, b.y - d.px(4)}, mix(pal::bg, pal::focus, 0.6f), d.px(7));
            d.text(d.semi, fs, {x + pad, cy - d.measure(d.semi, fs, "Ag").y / 2}, i == cur ? pal::text : alpha(hov ? pal::body : pal::dim, ok ? 1.0f : 0.5f), t[i].name);
            if (i == cur) d.rect({x + pad, b.y - d.px(3)}, {b.x - pad, b.y}, pal::teal, d.px(1));
            if (live) hit(a, b, -1, [this, i] { sv_go(i); });
            x = b.x;
        }
        if (lit) key(1, x + d.px(4));
        return y + h;
    }
    void sv_save_button(float x1, float cy, bool live) {
        float fs = d.fs(16), h = d.px(42), gw = glyph(G_Play, 0, 0, false);
        mini::string t = "Save changes";
        ImVec2 ts = d.measure(d.semi, fs, t);
        ImVec2 a = {x1 - ts.x - gw - d.px(46), cy - h / 2}, b = {x1, cy + h / 2};
        bool hov = live && hovered(a, b);
        if (sv.dirty) d.rect(a, b, hov ? mix(pal::teal, pal::text, 0.2f) : pal::teal, d.px(8));
        else d.outline(a, b, pal::line, d.px(8), d.px(1.25f));
        d.text(d.semi, fs, {a.x + d.px(16), cy - ts.y / 2}, sv.dirty ? pal::ink : pal::faint, t);
        glyph(G_Play, b.x - d.px(14) - gw, cy);
        if (live) hit(a, b, -1, [this] { sv_save_now(); });
        mini::string m = sv.dirty ? "Unsaved changes" : "No changes yet";
        ImVec2 ms = d.measure(d.reg, d.fs(14.5f), m);
        float mx0 = a.x - d.px(16) - ms.x;
        d.text(d.reg, d.fs(14.5f), {mx0, cy - ms.y / 2}, sv.dirty ? pal::gold : pal::faint, m);
        if (sv.dirty) d.dl->AddCircleFilled({mx0 - d.px(12), cy}, d.px(4), pal::gold, 16);
    }
    void sv_draw(Item &it, int k, bool foc, bool live, float lx0, float rx0, float rx1, float cx0, float cx1, float y0, float y1, float ly0, float ly1) {
        if (it.idx < 0 || it.idx >= (int)svrows.size()) return;
        SvRow &r = svrows[it.idx];
        if (r.k == SvRow::Grid) { sv_draw_grid(r, k, foc, live, rx0, rx1, y0, y1, ly0, ly1); return; }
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
        if (!r.pic.empty()) { float ps = y1 - y0 - d.px(16); sv_picture(r.pic, r.value, {tx, y0 + d.px(8)}, ps, fade); tx += ps + d.px(12); }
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
        d.text_spaced(d.semi, d.fs(12), {x, y}, pal::faint, sv_crumb(), d.px(1.5f));
        y += d.px(28);
        // [UIT 0581] the picture: the item of this box, or the item that is open (in the dye with the focus)
        const save::Entry *e = sv.page == SP_Item ? sv_ent() : nullptr;
        bool item = e && sv.cat != save::C_HORSE;
        bool other = item && !r.pic.empty() && r.swatch < 0 && r.key != "id";   // a row with a picture of its own (fused, ingredient)
        mini::string pic = item && r.swatch < 0 && !other ? sv_entry_pic(sv.cat, *e) : r.pic;
        mini::string title = item && !other ? sv_entry_title() : r.name;
        bool box = sv.page == SP_Pick || sv.page == SP_Cat || item;
        if (box && sv.cat != save::C_HORSE && !r.plus && (!pic.empty() || item)) {
            // [UIT 0582] armor as a model: more room for it
            const char *mid = nullptr;
            int mdye = 0;
            if (sv.cat == save::C_ARMOR && !other) {
                if (item) mid = e->v[0].s.c_str(), mdye = r.swatch >= 0 ? r.swatch : sv_dye_index(sv_dye_of(*e));
                else if (sv.page == SP_Cat && r.key.rfind("entry:", 0) == 0) {
                    int k = atoi(r.key.c_str() + 6);
                    if (k >= 0 && k < (int)sv.pouch[save::C_ARMOR].items.size()) { const save::Entry &q = sv.pouch[save::C_ARMOR].items[k]; mid = q.v[0].s.c_str(), mdye = sv_dye_index(sv_dye_of(q)); }
                } else if (sv.page == SP_Pick && r.key.rfind("pick:", 0) == 0) mid = r.key.c_str() + 5;
            }
            bool shown = false;
            if (mid) {
                float mh = mini::max((y1 - y) - d.px(136), (y1 - y) * 0.6f);
                if (sv_model(sv_wear(mid, mdye), {x - d.px(12), y}, {x + w + d.px(12), y + mh})) y += mh + d.px(16), shown = true;
            }
            if (!shown) {
            float ph = mini::min(w, (y1 - y) * 0.52f), ps = mini::min(ph - d.px(16), d.px(300));
            d.rect({x, y}, {x + w, y + ph}, pal::raised, d.px(10));
            sv_picture(pic, other ? r.value : title, {x + (w - ps) / 2, y + (ph - ps) / 2}, ps);
            y += ph + d.px(18);
            if (other) title = r.value;
            }
        }
        y += d.text(d.semi, d.fs(item || box ? 24 : 27), {x, y}, pal::text, title, w) + d.px(8);
        if (r.swatch >= 0) {
            d.text(d.semi, d.fs(17), {x, y}, pal::teal, r.swatch ? r.name + " dye" : mini::string("Not dyed"));
            y += d.px(28);
            mini::string t = r.accent ? "This is the dye it has now." : "Choose this to dye it.";
            if (sv_set_count(e->v[0].s.c_str()) > 1) t += " Dye whole set gives it to every piece of the set you carry.";
            d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, t, w);
            return;
        }
        if (item) {   // the open item: the row that has the focus, below its name
            if (sv.cat == save::C_ARMOR && r.key != "dye") { d.text(d.reg, d.fs(15), {x, y}, pal::dim, save::armor_dyeable(e->v[0].s.c_str()) ? sv_summary(sv.cat, *e) : mini::string("Cannot be dyed"), w); y += d.px(30); }
            if (!other) {
                d.text_fit(d.semi, d.fs(17), {x, y}, r.on ? pal::teal : pal::dim, r.name + (r.value.empty() || r.k == SvRow::Action || r.key == "id" ? mini::string() : ": " + r.value), w);
                y += d.px(28);
            }
            mini::string t = r.sub + (r.sub.empty() || r.detail.empty() || r.k == SvRow::Action ? "" : " ") + r.detail;
            if (r.k == SvRow::Action) t = r.detail;
            d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, t, w);
            return;
        }
        float bx = x;
        if (!r.value.empty() && r.k != SvRow::Action && !box) {
            d.text(d.semi, d.fs(19), {x, y}, r.on ? pal::teal : pal::dim, r.value);
            y += d.px(34);
        }
        if (r.changed) badge_flow(bx, y, x, w, "Changed", pal::teal, pal::tealSoft);
        if (!r.on && r.k != SvRow::Slot && r.key != "playtime") badge_flow(bx, y, x, w, "Not available now", pal::dim, pal::raised);
        if (bx > x) y += d.px(40);
        if (box) {
            if (!r.sub.empty()) y += d.text(d.semi, d.fs(16), {x, y}, pal::teal, r.sub, w) + d.px(10);
            d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, r.detail, w);
            return;
        }
        if (!r.sub.empty()) y = section(x, y, "WHAT IT IS", r.sub, w);
        if (!r.detail.empty()) y = section(x, y, "DETAILS", r.detail, w);
        if (sv.journal && sv.page == SP_Slots) y = section(x, y, "NOTE", "The game stopped in the middle of saving last time. Start the game once and let it finish before editing a save here.", w, pal::gold);
    }
