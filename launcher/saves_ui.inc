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
        bool play = false;                  // [UIT 0588] accept plays it
        ImU32 dot = 0;                      // [UIT 0587] the color of a marker
    };
    enum SvPage { SP_Slots, SP_Main, SP_Cat, SP_Item, SP_Pick, SP_Backups };
    struct SvState {
        SvPage page = SP_Slots;
        int sec = 0;                        // [UIT 0581] SP_Main: 0 player, 1 abilities, 2 this save
        double clock = 0;                   // [UIT 0584] scripts: the moment of his animation
        View3 view;                         // [UIT 0582] how the model is turned
        bool on_link = true;                // worn by Link, or the piece alone
        int preset = 0;                     // [UIT 0588] kViews
        int anim = 0;                       // the animation the buttons show, and when it was started (-1: he just stands)
        double anim_t = -1;
        double played = 0;                  // scripts: how far it is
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
        bool dock = false;                  // [UIT 0598] Armor: the panel under Link has the focus
        int dk = 0;                         // what of it: a dye, or DK_Set, DK_More, DK_Save
        int show = 0;                       // the piece on Link
        bool force = false;                 // scripts: this page without a model
    } sv;
    mini::vector<SvRow> svrows, svcells;
    GamePics pics;
    ArmorView armor;                        // [UIT 0582] the armor as a model
    bool svturn = false;                    // the mouse holds it
    bool svlift = false;                    // [UIT 0588] held with the right button: up and down
    int animheld = 0;                       // [UIT 0594] the button for the next (1) or previous (-1) animation is held
    double animnext = 0;
    bool l3held = false, l3used = false;
    bool svrise = false;                    // [UIT 0590] the right stick: height and zoom, not the camera
    GameText texts;                         // [UIT 0586] names of places
    int svpeek = -1;                        // the slot whose numbers svpeek_st has
    save::Stats svpeek_st;
    bool svpeek_ok = false;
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
            message("Close the game first", "Saves can only be edited while the game is closed.");
            return false;
        }
        return true;
    }
    const save::SlotInfo *sv_slot() const { return sv.slot >= 0 && sv.slot < (int)sv.slots.size() ? &sv.slots[sv.slot] : nullptr; }
    mini::string sv_slot_name() const { const save::SlotInfo *s = sv_slot(); return s ? s->label : mini::string("Save"); }

    mini::string tab_blurb() const {
        if (tab == TAB_EXTRA) return x_blurb();
        if (tab != TAB_SAVES) return kTabBlurb[tab];
        switch (sv.page) {
        case SP_Slots: return running ? "Close the game first." : "";
        case SP_Main: return sv_slot() && !sv_slot()->when.empty() ? "Saved " + sv_slot()->when : mini::string();
        case SP_Cat: {
            const save::Pouch &p = sv.pouch[sv.cat];
            return p.cap ? num(p.items.size()) + " of " + num(p.cap) + " slots" : mini::string();
        }
        case SP_Item: return sv_entry_title();
        case SP_Pick: return sv.pick == 2 ? "Fuse with" : sv.pick == 3 ? "Ingredient" : sv.pick == 1 ? "Add item" : "Swap item";
        case SP_Backups: return "Backups";
        }
        return "";
    }
    mini::string sv_entry_title() const {
        if (sv.entry < 0 || sv.entry >= (int)sv.pouch[sv.cat].items.size()) return "";
        return save::item_label(sv.pouch[sv.cat].items[sv.entry], sv.cat);
    }
    // ---- rows
    bool sv_match(const mini::string &text) const {
        if (swords.empty()) return true;
        mini::string n = search_norm(text);
        for (const mini::string &w : swords) if (n.find(w) == mini::string::npos) return false;
        return true;
    }
    void sv_add(SvRow r, float h = 72) {
        if (r.sub.empty() && r.pic.empty() && h > 60) h = 60;   // one line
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
        if (p == "Item_Cook_C_17") p += "_LifeMaxUp";   // [UIT 0586] an elixir has a picture for each effect, none for itself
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
        if (c == save::C_FOOD && !strcmp(id, "Item_Cook_C_17")) {   // [UIT 0586] an elixir: the bottle of its effect
            static const struct { const char *effect, *pic; } t[] = {
                {"AllSpeed", "AllSpeed"}, {"ClimbSpeedUp", "AllSpeed"}, {"SwimSpeedUp", "AllSpeed"}, {"SandMoveUp", "AllSpeed"}, {"SnowMoveUp", "AllSpeed"}, {"DivingMobilityUp", "AllSpeed"},
                {"AttackUp", "AttackUp"}, {"AttackUpCold", "AttackUp"}, {"AttackUpHot", "AttackUp"}, {"AttackUpThunderstorm", "AttackUp"}, {"DefenseUp", "DefenseUp"},
                {"ExStaminaMaxUp", "ExStaminaMaxUp"}, {"StaminaRecover", "StaminaRecover"}, {"LightEmission", "LightEmission"}, {"NotSlippy", "NotSlippy"}, {"QuietnessUp", "QuietnessUp"},
                {"ResistBurn", "ResistBurn"}, {"ResistCold", "ResistCold"}, {"ResistElectric", "ResistElectric"}, {"ResistHot", "ResistHot"}};
            uint32_t h = (uint32_t)e.v[save::field_index(c, "effect")].i;
            for (auto &x : t) if (save::hash(x.effect) == h) return mini::string(id) + "_" + x.pic;
            return sv_pic(id);
        }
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
    bool sv_rows_tab() const { return tab == TAB_SAVES || tab == TAB_EXTRA; }   // [UIT 0587] both are made of these rows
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
        if (!sv.dirty) { flash("No changes to save"); return; }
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
        if (!((sv.page == SP_Item && !sv_stage()) || sv_docked()) || sv.cat != save::C_ARMOR || !e || !save::armor_dyeable(e->v[0].s.c_str())) return;
        mini::string id = e->v[0].s;
        save::OptList ol = save::options(save::C_ARMOR, "dyeColor");
        const char *dye = sv_dye_of(*e);
        if (sv.page == SP_Cat && sv.dk < ol.n) dye = ol.o[sv.dk].value;   // [UIT 0598]
        const SvRow *f = sv.page == SP_Cat || items.empty() || items[focus[tab]].kind != Item::Sv ? nullptr : sv_row(items[focus[tab]].idx);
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
        flash(!ch ? mini::string("Set already dyed") : plural(n, "piece", "pieces") + " dyed: " + label);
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
    bool sv_model_shown() const { return (sv_is_open() || tab == TAB_EXTRA) && now - sv3at < 0.2 && modal.kind == Modal::None; }
    void sv_turn(float dx, float dy) {   // pixels
        sv.view.yaw += dx * 0.011f / d.s;
        sv.view.pitch = mini::clamp(sv.view.pitch + dy * 0.008f / d.s, -1.2f, 1.2f);
        if (sv.view.yaw > 6.2831853f) sv.view.yaw -= 6.2831853f; else if (sv.view.yaw < -6.2831853f) sv.view.yaw += 6.2831853f;
    }
    // [UIT 0588] higher and lower: 1 is the top of the head, -1 the feet
    void sv_lift(float by) { sv.view.height = mini::clamp(sv.view.height + by, -1.0f, 1.0f), sv.preset = -1; }
    void sv_zoom(float by) { sv.view.zoom = mini::clamp(sv.view.zoom * by, 1.0f, 6.0f), sv.preset = -1; }
    struct ViewAt { const char *name; float height, zoom; };
    static const ViewAt *sv_views(int *n) {
        static const ViewAt t[] = {{"Full", 0, 1}, {"Face", 0.80f, 4.2f}, {"Body", 0.28f, 2.1f}, {"Feet", -0.80f, 3.4f}};
        *n = (int)(sizeof t / sizeof *t);
        return t;
    }
    void sv_view(int k) { int n; const ViewAt *t = sv_views(&n); sv.preset = (k % n + n) % n, sv.view.height = t[sv.preset].height, sv.view.zoom = t[sv.preset].zoom; }
    void sv_stick(float x, float y) {
        bool map = x_map_shown();
        if (!map && !sv_model_shown()) return;
        auto dead = [](float v) { float a = mini::fabs(v); return a < 0.18f ? 0.0f : (v < 0 ? -1.0f : 1.0f) * (a - 0.18f) / 0.82f; };
        x = dead(x), y = dead(y);
        if (x == 0 && y == 0) return;
        dev = Device::Gamepad;
        if (map) { x_map_move(-x * 900 * d.s * (float)dt, -y * 900 * d.s * (float)dt); return; }
        if (l3held) l3used = true;
        if (svrise != l3held) { sv_lift(-y * 1.3f * (float)dt / SDL_sqrtf(sv.view.zoom)), sv_zoom(SDL_powf(4.0f, x * (float)dt)); return; }
        sv_turn(x * 290 * d.s * (float)dt, y * 190 * d.s * (float)dt);
    }
    void sv_l3(bool down) {   // [UIT 0590] pressed: the right stick changes between the camera and height and zoom; held: only until it is let go
        if (down) { l3held = sv_model_shown(), l3used = false; if (x_map_shown()) x_layer(1); }
        else { if (l3held && !l3used && sv_model_shown()) svrise = !svrise; l3held = false; }
    }
    bool sv_wheel(float n) {   // over the model: closer
        if (x_map_wheel(n)) return true;
        if (!sv_model_shown() || !hovered(sv3a, sv3b)) return false;
        sv_zoom(n > 0 ? 1.12f : 1 / 1.12f);
        return true;
    }
    bool sv_right_drag(bool down) { svlift = down && sv_model_shown() && hovered(sv3a, sv3b); return svlift; }
    void sv_link_toggle() { sv.on_link = !sv.on_link; sv_view(0); }

    // ---- [UIT 0588] animations: Link's by our own names, a creature's by the game's
    enum Shown { M_Armor, M_Creature, M_Still };
    Shown svshown = M_Armor;
    mini::vector<AnimName3> xanims;         // the creature's
    int anim_count() const { return svshown == M_Armor ? (sv.on_link ? kLinkAnimCount : 0) : svshown == M_Creature ? (int)xanims.size() : 0; }
    mini::string anim_label(int i) const {
        if (i < 0 || i >= anim_count()) return "";
        if (svshown == M_Armor) return kLinkAnims[i].label;
        mini::string t = xanims[i].name;
        for (char &c : t) if (c == '_') c = ' ';
        return t;
    }
    mini::string anim_name(int i) const { return i < 0 || i >= anim_count() ? mini::string() : svshown == M_Armor ? mini::string(kLinkAnims[i].name) : xanims[i].name; }
    double anim_length(int i) const {
        if (i < 0 || i >= anim_count()) return 0;
        if (svshown == M_Armor) return play_length(kLinkAnims[i].frames, kLinkAnims[i].loop);
        return play_length(xanims[i].frames, xanims[i].frames < 45);
    }
    bool anim_on() const { return sv.anim_t >= 0 && now - sv.anim_t < anim_length(sv.anim); }
    void anim_play() { if (anim_on()) sv.anim_t = -1; else if (anim_count()) sv.anim_t = now; }
    void anim_hold(int by) { animheld = by, animnext = now + 0.4; }   // [UIT 0594] held: on through them
    void anim_held() {   // once a frame
        if (!animheld) return;
        if (tab != TAB_EXTRA || xp.page != X_Museum || !sv_model_shown() || !anim_count()) { animheld = 0; return; }
        if (now >= animnext) anim_pick(sv.anim + animheld), animnext = now + 0.14;
    }
    void anim_pick(int i) { int n = anim_count(); if (n) sv.anim = (i % n + n) % n, sv.anim_t = now, sv_row_values(); }
    void sv_row_values() { if (tab == TAB_SAVES && sv.page == SP_Item) build_items(), clamp_focus(); }   // the rows say the same as the buttons

    void round_button(ImVec2 a, ImVec2 b, bool live, int kind, mini::function<void()> fn) {   // kind: 0 .. 3 a chevron (right, down, left, up), 4 play, 5 stop
        bool hov = live && hovered(a, b);
        d.rect(a, b, hov ? pal::focus : alpha(pal::panel, 0.9f), d.px(8));
        d.outline(a, b, hov ? pal::teal : pal::line, d.px(8), d.px(1));
        ImVec2 o = {(a.x + b.x) / 2, (a.y + b.y) / 2};
        ImU32 c = hov ? pal::teal : pal::body;
        float r = d.px(6);
        if (kind < 4) d.chevron(o, d.px(5.5f), c, kind);
        else if (kind == 4) d.dl->AddTriangleFilled({o.x - r * 0.7f, o.y - r}, {o.x - r * 0.7f, o.y + r}, {o.x + r, o.y}, c);
        else d.rect({o.x - r * 0.8f, o.y - r * 0.8f}, {o.x + r * 0.8f, o.y + r * 0.8f}, c, d.px(1));
        if (live) hit(a, b, -1, mini::move(fn));
    }
    // ---- [UIT 0598] Armor: Link on the open page, and below him the dyes of the piece he has on
    enum { DK_Set = 100, DK_More, DK_Save, DK_Side = 110, DK_Anim = 120 };   // DK_Side: Outfit / Piece, then the views; DK_Anim: back, play, on
    mini::vector<int> svworn;               // the pieces of the list on him
    bool sv_stage() {
        if (tab != TAB_SAVES || sv.slot < 0 || sv.cat != save::C_ARMOR || !sv.pouch_ok[save::C_ARMOR]) return false;
        if (!(sv.page == SP_Cat || sv.page == SP_Item || (sv.page == SP_Pick && sv.pick < 2))) return false;
        ArmorView::State s = armor.state();
        return sv.force || (s != ArmorView::Off && s != ArmorView::Missing);
    }
    bool sv_docked() { return sv.dock && sv.page == SP_Cat && sv_ent() && sv_stage(); }
    bool sv_can_dye() { save::Entry *e = sv_ent(); return e && save::armor_dyeable(e->v[0].s.c_str()); }
    void sv_dock_on(int i) {
        sv.entry = sv.show = i, sv.dock = true;
        sv.dk = sv_can_dye() ? sv_dye_index(sv_dye_of(*sv_ent())) : (int)DK_More;
    }
    void sv_dock_press(int k) {
        if (!sv_ent()) return;
        save::OptList ol = save::options(save::C_ARMOR, "dyeColor");
        if (k >= 0 && k < ol.n) { if (sv_can_dye()) sv_set_enum("dyeColor", ol.o[k].value); }
        else if (k == DK_Set) { if (sv_can_dye()) sv_dye_set(); }
        else if (k == DK_More) sv_page(SP_Item, "id");
        else if (k == DK_Save) sv_save_now();
        else if (k == DK_Side) sv_link_toggle();
        else if (k > DK_Side && k < DK_Anim) sv_view(k - DK_Side - 1);
        else if (k == DK_Anim + 1) anim_play();
        else if (k >= DK_Anim) anim_pick(sv.anim + (k == DK_Anim ? -1 : 1));
    }
    bool sv_dock_key(const Action &a) {
        int n = save::options(save::C_ARMOR, "dyeColor").n;
        bool dye = sv_can_dye(), wrap = a.repeat == 0;
        int &k = sv.dk;
        int views;
        sv_views(&views);
        const bool side = k >= DK_Side && k < DK_Anim, moves = anim_count() > 0;
        const int last = DK_Side + views, home = dye ? sv_dye_index(sv_dye_of(*sv_ent())) : (int)DK_More;
        if (k >= DK_Anim && !moves) k = DK_Side;               // the piece alone: nothing to play
        switch (a.a) {
        case A_Left: case A_Right: {
            int by = a.a == A_Left ? -1 : 1;
            if (k < DK_Set) k = k + by < 0 ? (wrap ? n - 1 : 0) : k + by >= n ? (wrap ? 0 : n - 1) : k + by;
            else if (k < DK_Side) k = mini::clamp(k + by, dye ? (int)DK_Set : (int)DK_More, (int)DK_Save);
            else if (side) { if (by < 0 && moves) k = DK_Anim + 2; }
            else k = k + by > DK_Anim + 2 ? (int)DK_Side : mini::max(k + by, (int)DK_Anim);
            return true;
        }
        case A_Up:                                             // the buttons, the dyes, what is above them on that side
            if (side) k = mini::max(k - 1, (int)DK_Side);
            else if (k >= DK_Anim) return true;
            else if (k >= DK_Set && dye) k = home;
            else k = moves && (k < DK_Set ? k < n / 2 : k != DK_Save) ? DK_Anim + 1 : last;
            return true;
        case A_Down:
            if (side && k < last) k++;
            else if (k >= DK_Side) k = home;
            else if (k < DK_Set) k = DK_Save;
            return true;
        case A_Accept: sv_dock_press(k); return true;
        case A_Back: sv.dock = false; return true;
        case A_Reset: if (dye) sv_dye_set(); return true;
        case A_Grab: sv_link_toggle(); return true;
        case A_PagePrev: case A_PageNext: case A_Play: return false;
        default: sv.dock = false; return false;
        }
    }
    void side_button(ImVec2 a, ImVec2 b, const char *t, bool on, bool live, bool foc, mini::function<void()> fn) {
        bool hov = live && hovered(a, b);
        d.rect(a, b, on ? pal::focus : alpha(pal::panel, hov ? 0.95f : 0.75f), d.px(6));
        d.outline(a, b, on || hov ? pal::teal : pal::line, d.px(6), d.px(on ? 1.5f : 1));
        if (foc) d.ring(a, b);
        ImVec2 ts = d.measure(d.semi, d.fs(14.5f), t);
        d.text(d.semi, d.fs(14.5f), {(a.x + b.x - ts.x) / 2, (a.y + b.y - ts.y) / 2}, on || hov ? pal::text : pal::dim, t);
        if (live) hit(a, b, -1, mini::move(fn));
    }
    void sv_stage_draw(const SvRow *r, float x0, float y0, float x1, float y1) {
        bool live = modal.kind == Modal::None, cat = sv.page == SP_Cat, pad_dev = dev == Device::Gamepad;
        mini::vector<save::Entry> &all = sv.pouch[save::C_ARMOR].items;
        save::OptList ol = save::options(save::C_ARMOR, "dyeColor");
        mini::string id, title;
        int own = 0, dye = 0;                                  // the dye it has, the dye it is shown in
        const bool docked = sv_docked();
        if (cat) {
            if (!docked && r && r->key.rfind("entry:", 0) == 0) sv.show = atoi(r->key.c_str() + 6);
            if (all.empty()) return;
            sv.show = mini::clamp(docked ? sv.entry : sv.show, 0, (int)all.size() - 1);
            id = all[sv.show].v[0].s, own = dye = sv_dye_index(sv_dye_of(all[sv.show])), title = save::item_label(all[sv.show], save::C_ARMOR);
        } else if (sv.page == SP_Pick && r && r->key.rfind("pick:", 0) == 0) id = r->key.substr(5), title = r->name;
        else if (save::Entry *e = sv_ent()) {
            id = e->v[0].s, own = dye = sv_dye_index(sv_dye_of(*e)), title = sv_entry_title();
            if (r && r->swatch >= 0) dye = r->swatch;
        } else return;
        const bool can = save::armor_dyeable(id.c_str());
        // the panel's place, and the dye under the mouse or the focus
        float pad = d.px(20), ph = d.px(cat ? 166 : 0), py = y1 - ph, sy = py + d.px(72), sw = (x1 - x0 - pad * 2) / mini::max(ol.n, 1), rr = mini::min(d.px(14), sw * 0.40f);
        if (cat && can) {
            if (docked && sv.dk < ol.n) dye = sv.dk;
            if (live) for (int i = 0; i < ol.n; i++) if (hovered({x0 + pad + sw * i, sy - d.px(20)}, {x0 + pad + sw * (i + 1), sy + d.px(20)}) && !pad_dev) dye = i;
        }
        mini::vector<Wear3> w = sv_wear(id.c_str(), dye);
        svworn.clear();
        if (cat) {
            svworn.push_back(sv.show);
            for (size_t i = 1; i < w.size(); i++)
                for (int k = 0; k < (int)all.size(); k++) if (all[k].v[0].s == w[i].id) { svworn.push_back(k); break; }
        }
        // Link
        float my1 = py;
        if (!sv_model(w, {x0, y0}, {x1, my1}, M_Armor, true)) {
            float ps = mini::min((my1 - y0) * 0.8f, d.px(300));
            sv_picture(sv_dyed(id.c_str(), dye < ol.n ? ol.o[dye].value : ""), title, {(x0 + x1 - ps) / 2, (y0 + my1 - ps) / 2}, ps);
        }
        // beside him: the outfit or the piece alone, and how close
        float bw = d.px(84), bh = d.px(34), bx = x1 - bw, by = y0 + d.px(26);
        if (cat) {   // the other pages: Link and the list, nothing twice
        side_button({bx, by}, {bx + bw, by + bh}, sv.on_link ? "Outfit" : "Piece", false, live, docked && sv.dk == DK_Side, [this] { sv_link_toggle(); });
        if (pad_dev) stick_glyph(bx - d.px(34), by + bh / 2, true);
        by += bh + d.px(22);
        int nv;
        const ViewAt *vt = sv_views(&nv);
        for (int i = 0; i < nv; i++, by += bh + d.px(8)) side_button({bx, by}, {bx + bw, by + bh}, vt[i].name, sv.preset == i, live, docked && sv.dk == DK_Side + 1 + i, [this, i] { sv_view(i); sv_refresh(); });
        }
        // on the left: what moves the camera, and above it the animations
        const bool rise = svrise != l3held;
        const char *words[3] = {pad_dev && rise ? "Height / zoom" : "Camera", !pad_dev ? "Zoom" : rise ? "Camera" : "Height / zoom", "Height"};
        float hy = my1 - d.px(24), hf = d.fs(13.5f), th2 = d.measure(d.reg, hf, "Ag").y / 2;
        for (int i = pad_dev ? 1 : 2; i >= 0; i--, hy -= d.px(30)) {
            if (pad_dev) stick_glyph(x0, hy, i == 1, i == 1 ? "L" : "R"); else mouse_glyph(x0, hy, i);
            d.text(d.reg, hf, {x0 + d.px(32), hy - th2}, pal::dim, words[i]);
        }
        if (anim_count() > 0 && cat) {
            float q = d.px(32), ay = y0 + d.px(26);
            bool on = snap ? sv.played > 0 : anim_on();
            round_button({x0, ay}, {x0 + q, ay + q}, live, 2, [this] { anim_pick(sv.anim - 1); });
            round_button({x0 + q + d.px(6), ay}, {x0 + q * 2 + d.px(6), ay + q}, live, on ? 5 : 4, [this] { anim_play(); });
            round_button({x0 + q * 2 + d.px(12), ay}, {x0 + q * 3 + d.px(12), ay + q}, live, 0, [this] { anim_pick(sv.anim + 1); });
            if (docked && sv.dk >= DK_Anim) { float fx = x0 + (q + d.px(6)) * (sv.dk - DK_Anim); d.ring({fx, ay}, {fx + q, ay + q}); }
            d.text_fit(d.semi, d.fs(14.5f), {x0, ay + q + d.px(8)}, on ? pal::teal : pal::body, anim_label(sv.anim), d.px(150));
        }
        if (!cat) return;
        // the panel
        d.rect({x0, py}, {x1, y1}, alpha(pal::panel, 0.94f), d.px(8));
        d.outline({x0, py}, {x1, y1}, pal::line, d.px(8), 1);
        mini::string dl = !can ? mini::string("Can't be dyed") : dye < ol.n ? mini::string(ol.o[dye].label) : mini::string();
        ImVec2 ds = d.measure(d.semi, d.fs(16), dl), ts = d.measure(d.semi, d.fs(20), "Ag");
        float ty = py + d.px(17);
        d.text_fit(d.semi, d.fs(20), {x0 + pad, ty}, pal::text, title, x1 - x0 - pad * 2 - ds.x - d.px(16));
        d.text(d.semi, d.fs(16), {x1 - pad - ds.x, ty + (ts.y - ds.y) / 2}, can ? pal::gold : pal::dim, dl);
        const int at = sv.show;
        for (int i = 0; i < ol.n && can; i++) {
            ImVec2 o = {x0 + pad + sw * (i + 0.5f), sy};
            ImU32 col = sv_dye_color(ol.o[i].value);
            bool f = docked && sv.dk == i, hov = live && !pad_dev && hovered({o.x - sw / 2, sy - d.px(20)}, {o.x + sw / 2, sy + d.px(20)});
            if (col) d.dl->AddCircleFilled(o, rr, col, 40), d.dl->AddCircle(o, rr, alpha(pal::text, 0.35f), 40, d.px(1));
            else d.dl->AddCircle(o, rr, pal::dim, 40, d.px(1.5f)), d.dl->AddLine({o.x - rr * 0.68f, o.y + rr * 0.68f}, {o.x + rr * 0.68f, o.y - rr * 0.68f}, pal::dim, d.px(1.5f));
            if (i == own) d.dl->AddCircle(o, rr + d.px(3), pal::teal, 40, d.px(1.75f));
            if (f || hov) d.dl->AddCircle(o, rr + d.px(3), pal::gold, 40, d.px(2.25f));
            if (live) hit({o.x - sw / 2, sy - d.px(20)}, {o.x + sw / 2, sy + d.px(20)}, -1, [this, i, at] { sv_dock_on(at); sv.dk = i; sv_dock_press(i); });
        }
        float gap = d.px(10), bw3 = x1 - x0 - pad * 2 - gap * 2, by0 = y1 - d.px(58), by1 = y1 - d.px(16);
        float ws[3] = {bw3 * 0.40f, bw3 * 0.20f, bw3 * 0.40f}, x = x0 + pad;
        const char *names[3] = {"Dye whole set", "More", "Save changes"};
        for (int i = 0; i < 3; x += ws[i++] + gap) {
            ImVec2 a = {x, by0}, b = {x + ws[i], by1};
            bool ok = i == 0 ? can : i == 2 ? sv.dirty : true, gold = i == 2 && ok, hov = live && ok && hovered(a, b), f = docked && sv.dk == DK_Set + i;
            d.rect(a, b, gold ? (hov ? mix(pal::gold, pal::text, 0.2f) : pal::gold) : hov || f ? pal::focus : alpha(pal::bg, 0.5f), d.px(6));
            if (!gold) d.outline(a, b, ok ? pal::teal : pal::line, d.px(6), d.px(1));
            if (f) d.ring(a, b);
            const bool key = i == 2 || (i == 0 && docked && can);
            float gw = key ? glyph(i ? G_Play : G_Reset, 0, 0, false) + d.px(10) : 0;
            ImVec2 ns = d.measure(d.semi, d.fs(15), names[i]);
            float tx = mini::max(a.x + d.px(8), (a.x + b.x - ns.x - gw) / 2);
            d.text_fit(d.semi, d.fs(15), {tx, (a.y + b.y - ns.y) / 2}, gold ? pal::ink : ok ? pal::text : pal::faint, names[i], b.x - tx - gw);
            if (key) glyph(i ? G_Play : G_Reset, tx + ns.x + d.px(10), (a.y + b.y) / 2);
            if (live) hit(a, b, -1, [this, i, at] { if (!sv_docked()) sv.entry = at; sv_dock_press(DK_Set + i); });
        }
    }

    // Draws the model in a box; false: there is none (then the picture is shown).
    bool sv_model(const mini::vector<Wear3> &w, ImVec2 a, ImVec2 b, Shown what = M_Armor, bool stage = false) {   // stage: [UIT 0598] on the page itself, with a ring on the floor
        if (what != svshown) svshown = what, sv.anim = 0, sv.anim_t = -1;
        bool bar = anim_count() > 0, still = what == M_Still || (what == M_Creature && !armor.moves());
        float m = stage ? 0 : d.px(8), low = d.px(stage ? 36 * mini::clamp(1 - (sv.view.zoom - 1) * 4, 0.0f, 1.0f) : bar ? 60 : 18);   // (close up he goes down to the panel)
        double played = snap ? sv.played : now - sv.anim_t;
        bool play = bar && (snap ? sv.played > 0 : anim_on());
        armor.want(w, sv.view, (int)(b.x - a.x - m * 2), (int)(b.y - a.y - m * 2 - low), now, still ? 0 : snap ? sv.clock : now,
                   play ? anim_name(sv.anim) : mini::string(), play ? played : 0, play ? anim_length(sv.anim) : 0);
        ArmorView::State s = armor.state();
        SDL_Texture *t = armor.frame(ren);
        if (s == ArmorView::Off || s == ArmorView::Missing) return false;
        sv3a = a, sv3b = b, sv3at = now;
        if (!stage) d.rect(a, b, mix(pal::panel, pal::raised, 0.75f), d.px(10));
        else if (t && armor.floor) {
            d.dl->PushClipRect(a, b, true);
            ImVec2 q[ArmorView::RING];
            for (int j = 0; j < 2; j++) {
                for (int i = 0; i < ArmorView::RING; i++) q[i] = {mini::floor(a.x) + armor.ring[j][i][0], mini::floor(a.y) + armor.ring[j][i][1]};
                if (!j) d.dl->AddConvexPolyFilled(q, ArmorView::RING, alpha(pal::teal, 0.10f));
                d.dl->AddPolyline(q, ArmorView::RING, alpha(pal::teal, j ? 0.55f : 0.95f), ImDrawFlags_Closed, d.px(j ? 1.0f : 2.0f));
            }
            d.dl->PopClipRect();
        }
        if (t) d.dl->AddImage((ImTextureID)(intptr_t)t, {mini::floor(a.x + m), mini::floor(a.y + m)}, {mini::floor(a.x + m) + armor.tw, mini::floor(a.y + m) + armor.th});
        bool live = modal.kind == Modal::None, pad_dev = dev == Device::Gamepad;
        if (live) hit(a, b, -1, [this] { svturn = true; });
        if (stage) return true;
        if (what == M_Armor) {   // alone / on Link
            mini::string l = sv.on_link ? "Outfit" : "Piece";
            float fs = d.fs(13.5f), gw = pad_dev ? d.px(24) + d.px(6) : 0;
            ImVec2 ts = d.measure(d.semi, fs, l);
            ImVec2 ba = {b.x - ts.x - gw - d.px(30), a.y + d.px(10)}, bb = {b.x - d.px(10), a.y + d.px(40)};
            bool hov = live && hovered(ba, bb);
            d.rect(ba, bb, hov ? pal::focus : alpha(pal::panel, 0.85f), d.px(15));
            d.outline(ba, bb, hov ? pal::teal : pal::line, d.px(15), d.px(1));
            float cy = (ba.y + bb.y) / 2, tx = ba.x + d.px(10);
            if (pad_dev) { stick_glyph(tx, cy, true), tx += gw; }
            d.text(d.semi, fs, {tx, cy - ts.y / 2}, pal::body, l);
            if (live) hit(ba, bb, -1, [this] { sv_link_toggle(); });
        }
        float hf = d.fs(13), hy = b.y - d.px(18), gap = d.px(18), in = d.px(7), th2 = d.measure(d.reg, hf, "Ag").y / 2;
        if (bar) {   // the animations: back, its name, on, play
            float q = d.px(32), nw = mini::min(d.px(180), b.x - a.x - q * 3 - d.px(60)), all = q * 3 + nw + d.px(8), x = (a.x + b.x - all) / 2, y = hy - d.px(20) - q;
            bool on = snap ? play : anim_on();
            round_button({x, y}, {x + q, y + q}, live, 2, [this] { anim_pick(sv.anim - 1); });
            mini::string l = anim_label(sv.anim);
            float lw = mini::min(d.measure(d.semi, d.fs(14.5f), l).x, nw - d.px(12));
            d.text_fit(d.semi, d.fs(14.5f), {x + q + (nw - lw) / 2, y + q / 2 - d.measure(d.semi, d.fs(14.5f), "Ag").y / 2}, on ? pal::teal : pal::body, l, nw - d.px(10));
            round_button({x + q + nw, y}, {x + q * 2 + nw, y + q}, live, 0, [this] { anim_pick(sv.anim + 1); });
            round_button({x + q * 2 + nw + d.px(8), y}, {x + all, y + q}, live, on ? 5 : 4, [this] { anim_play(); });
        }
        // what moves it: icons and a word, along the bottom
        static const char *const both = "Height / zoom";
        bool rise = svrise != l3held;
        struct { const char *w; int g; } h[4] = {{pad_dev && rise ? both : "Camera", 0}, {!pad_dev ? "Zoom" : rise ? "Camera" : both, 1}, {"Height", 2}};
        int nh = 2 + !pad_dev;
        if (pad_dev && bar && tab == TAB_EXTRA) h[2] = {"Previous", 3}, h[3] = {"Next", 4}, nh = 4;   // [UIT 0594] the animations; an armor's page has a row for them
        float g = d.px(24), all = -gap;
        auto wide = [&](int i) { return h[i].g < 3 ? g : glyph(h[i].g == 3 ? G_Reset : G_Grab, 0, 0, false); };
        for (int i = 0; i < nh; i++) all += wide(i) + in + d.measure(d.reg, hf, h[i].w).x + gap;
        if (all > b.x - a.x - d.px(16)) gap = mini::max(d.px(6), gap - (all - (b.x - a.x - d.px(16))) / (float)(nh - 1)), all = mini::min(all, b.x - a.x - d.px(16));   // a small window
        float hx = (a.x + b.x - all) / 2;
        for (int i = 0; i < nh; i++) {
            if (h[i].g >= 3) glyph(h[i].g == 3 ? G_Reset : G_Grab, hx, hy);
            else if (pad_dev) stick_glyph(hx, hy, i == 1, i == 1 ? "L" : "R"); else mouse_glyph(hx, hy, h[i].g);
            d.text(d.reg, hf, {hx + wide(i) + in, hy - th2}, pal::dim, h[i].w);
            hx += wide(i) + in + d.measure(d.reg, hf, h[i].w).x + gap;
        }
        return true;
    }
    void stick_glyph(float x, float cy, bool press, const char *name = "R") {   // a stick: moved (arrows around it), or pressed
        float r = d.px(12);
        ImVec2 o = {x + r, cy};
        if (press) {
            d.dl->AddCircleFilled(o, r, pal::raised, 28), d.dl->AddCircle(o, r, alpha(pal::faint, 0.9f), 28, d.px(1.25f));
            d.dl->AddTriangleFilled({o.x - d.px(3), cy - r - d.px(4.5f)}, {o.x + d.px(3), cy - r - d.px(4.5f)}, {o.x, cy - r - d.px(1)}, pal::dim);
        } else {
            r = d.px(8);
            d.dl->AddCircleFilled(o, r, pal::raised, 28), d.dl->AddCircle(o, r, alpha(pal::faint, 0.9f), 28, d.px(1.25f));
            for (int k = 0; k < 4; k++) {
                float dx = k == 0 ? 1.0f : k == 1 ? -1.0f : 0, dy = k == 2 ? 1.0f : k == 3 ? -1.0f : 0, i = d.px(10), e = d.px(13), q = d.px(2.6f);
                d.dl->AddTriangleFilled({o.x + dx * e, o.y + dy * e}, {o.x + dx * i + dy * q, o.y + dy * i + dx * q}, {o.x + dx * i - dy * q, o.y + dy * i - dx * q}, pal::dim);
            }
        }
        ImVec2 s = d.measure(d.semi, d.fs(11), name);
        d.text(d.semi, d.fs(11), {o.x - s.x / 2, cy - s.y / 2}, pal::body, name);
    }
    void mouse_glyph(float x, float cy, int lit) {        // a mouse with its left button (0), wheel (1) or right button (2) lit
        bool wheel = lit == 1;
        float w = d.px(8), h = d.px(11.5f), cx = x + d.px(12);
        ImVec2 a = {cx - w, cy - h}, b = {cx + w, cy + h};
        d.rect(a, b, pal::raised, w);
        if (lit == 0) d.dl->AddRectFilled({a.x, a.y}, {cx, cy - d.px(1)}, pal::teal, w, ImDrawFlags_RoundCornersTopLeft);
        if (lit == 2) d.dl->AddRectFilled({cx, a.y}, {b.x, cy - d.px(1)}, pal::teal, w, ImDrawFlags_RoundCornersTopRight);
        d.outline(a, b, alpha(pal::faint, 0.95f), w, d.px(1.25f));
        d.dl->AddLine({a.x, cy - d.px(1)}, {b.x, cy - d.px(1)}, alpha(pal::faint, 0.95f), d.px(1));
        if (!wheel) d.dl->AddLine({cx, a.y}, {cx, cy - d.px(1)}, alpha(pal::faint, 0.95f), d.px(1));
        else d.rect({cx - d.px(2), a.y + d.px(3)}, {cx + d.px(2), cy - d.px(3)}, pal::teal, d.px(2));
    }

    bool sv_can_add() const { return sv.page == SP_Cat && sv.cat != save::C_HORSE && sv.pouch_ok[sv.cat] && !sv.pouch[sv.cat].full(); }
    // The buttons of an open save, before the usual ones (App::handle). True: done.
    bool sv_key(const Action &a) {
        if (tab == TAB_EXTRA) return x_key(a);
        if (!sv_is_open()) return false;
        if (sv_docked() && sv_dock_key(a)) return true;   // [UIT 0598]
        switch (a.a) {
        case A_PagePrev: case A_PageNext:
            if (sv.page == SP_Pick) return false;   // a long list: page through it
            sv_go(sv_sec() + (a.a == A_PageNext ? 1 : -1));
            return true;
        case A_Play: sv_save_now(); return true;
        case A_Grab:
            if (sv_can_add()) { sv.pick = 1; sv_page(SP_Pick); }
            else if (sv.page == SP_Item && sv.cat == save::C_ARMOR) sv_link_toggle();
            else if (sv.page == SP_Cat && sv.pouch_ok[sv.cat] && sv.cat != save::C_HORSE) flash("Inventory full");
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
        confirm("Quit without saving?", sv_slot_name() + " has unsaved changes.", "Quit", true, [this] { quit = true; });
        modal.cancel = "Keep editing";
        return true;
    }

    void sv_heading(const char *t) { if (!searching()) items.push_back({Item::Heading, -1, t, "sv", 46}); }
    void sv_note(int kind, const mini::string &t) { sv.note = t, sv.note_kind = kind; items.push_back({Item::Note, 5 + (kind == 2), t, "sv", 56}); }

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
        r.detail = detail + (detail.empty() ? "" : " ") + sv_fmt(lo, scale, unit) + " \xE2\x80\x93 " + sv_fmt(hi, scale, unit);
        r.step = [cur, lo, hi, step, set](int dir, int rep) {
            long long mult = rep > 30 ? 10 : rep > 12 ? 4 : 1;
            if (hi - lo > 5000 && rep > 30) mult = 100;
            long long nv = cur + dir * step * mult;
            nv = nv < lo ? lo : nv > hi ? hi : nv;
            if (nv != cur) set(nv);
        };
        mini::string title = name;
        r.accept = [this, cur, lo, hi, scale, set, title, unit] {
            mini::string body = sv_fmt(lo, scale, unit) + " \xE2\x80\x93 " + sv_fmt(hi, scale, unit);
            sv_edit(title, body, "", sv_fmt(cur, scale, ""), [lo, hi, scale, set](const mini::string &t, mini::string *err) {
                char *end = nullptr;
                double v = SDL_strtod(t.c_str(), &end);
                if (t.empty() || end == t.c_str() || *end || v != SDL_floor(v) || v * scale < lo || v * scale > hi) {
                    *err = "Enter " + sv_fmt(lo, scale, "") + " \xE2\x80\x93 " + sv_fmt(hi, scale, "");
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
        sv.page = p, sv.dock = false;
        sv.want_key = want, sv.col = 0;
        if (p == SP_Slots) sv.scanned = false;
        query[tab].clear();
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

    // [UIT 0581] the readers of the player's game files (each starts once)
    void sv_game_files() {
        mini::string r = romfs_path();
        if (r.empty()) r = join(dir, "data/romfs");
        pics.start(r), texts.start(r);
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
        sv_game_files();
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
            confirm("Leave without saving?", sv_slot_name() + " has unsaved changes.", "Leave", true, leave);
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
        flash("Saved");
        sv_refresh();
    }

    void sv_restore(const save::BackupInfo &b) {
        const save::SlotInfo *s = sv_slot();
        if (!s || !sv_guard()) return;
        mini::string label = b.label, path = b.path;
        confirm("Restore this backup?", label + " replaces " + s->label + ". Your current save is backed up first.", "Restore", false, [this, path] {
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
        if (!sv_rows_tab() || items.empty() || focus[tab] >= (int)items.size() || items[focus[tab]].kind != Item::Sv) return "";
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
        if (tab == TAB_EXTRA) x_build(); else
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
            sv_note(2, "The game closed while saving. Start it once before editing.");
        sv_heading("Save slots");
        if (sv.slots.empty() && !searching()) {
            sv_note(1, "No saves found in " + join(sv_profile(), "save"));
        }
        sv_game_files();                    // [UIT 0586] the photos, and the names of the places
        svpeek = -1;
        for (int k = 0; k < (int)sv.slots.size(); k++) {
            const save::SlotInfo &s = sv.slots[k];
            SvRow r;
            r.pic = sv_photo(s);
            r.k = SvRow::Slot, r.key = "slot:" + mini::to_string(k), r.name = s.label + (s.autosave ? "  (autosave)" : "");
            r.sub = s.valid ? (s.when.empty() ? mini::string() : s.when) : s.note;
            r.value = s.valid ? "Edit" : "Not editable";
            r.on = s.valid;
            r.detail = s.valid ? ""
                               : "Load it in the game and save once to edit it here.";
            if (s.valid) r.accept = [this, k] { sv_open(k); };
            sv_add(mini::move(r), 96);
        }
        sv_heading("More");
        if (!searching()) sv_note(1, "Save layout and item names: Marc Robledo's savegame editors (MIT license). See NOTICE-savegame-editor.md.");
        sv_action("folder", "Save folder", "", "", [this] { mini::string p = join(sv_profile(), "save"); SDL_CreateDirectory(p.c_str()); open_path(p); });
        sv_action("backupfolder", "Backup folder", "", "", [this] { mini::string p = sv_backup_dir(); SDL_CreateDirectory(p.c_str()); open_path(p); });
    }

    // [UIT 0586] the photo the game took with this save
    static mini::string sv_photo(const save::SlotInfo &s) { return "photo:" + mini::to_string((long long)s.photo) + "|" + s.dir + "/caption.sav"; }
    void sv_photo_box(const save::SlotInfo &s, ImVec2 a, ImVec2 b, float round) {
        GamePics::State st = GamePics::Off;
        SDL_Texture *t = pics.get(ren, sv_photo(s), &st, now);
        d.rect(a, b, pal::raised, round);
        if (t) d.dl->AddImageRounded((ImTextureID)(intptr_t)t, a, b, {0, 0}, {1, 1}, IM_COL32(255, 255, 255, 255), round);
        else if (st == GamePics::Missing) { ImVec2 ts = d.measure(d.reg, d.fs(13), "No photo"); if (ts.x < b.x - a.x) d.text(d.reg, d.fs(13), {(a.x + b.x - ts.x) / 2, (a.y + b.y - ts.y) / 2}, pal::faint, "No photo"); }
        d.outline(a, b, pal::line, round, d.px(1));
    }
    // the panel for a slot: its photo, where and when it was saved, and what Link had
    void sv_slot_detail(int k, float x, float y, float w) {
        const save::SlotInfo &s = sv.slots[k];
        float ph = w * 9 / 16;
        sv_photo_box(s, {x, y}, {x + w, y + ph}, d.px(10));
        y += ph + d.px(20);
        const char *place = texts.place(s.place.c_str());
        if (*place) y += d.text(d.semi, d.fs(25), {x, y}, pal::text, place, w) + d.px(4);
        else y += d.text(d.semi, d.fs(25), {x, y}, pal::text, s.label, w) + d.px(4);
        mini::string l = *place ? s.label : mini::string();
        if (s.autosave) l += l.empty() ? "Autosave" : " (autosave)";
        if (!s.when.empty()) l += (l.empty() ? "" : "  \xC2\xB7  ") + s.when;
        y += d.text(d.reg, d.fs(15.5f), {x, y}, pal::dim, l, w) + d.px(18);
        if (!s.valid) { d.text(d.reg, d.fs(15.5f), {x, y}, pal::gold, s.note + ". Load it in the game and save once to edit it here.", w); return; }
        if (svpeek != k) {
            mini::string b, why;
            save::Save f;
            svpeek = k, svpeek_ok = save::read_file(s.progress, &b) && f.load(b, &why) && save::read_stats(f, &svpeek_st);
        }
        if (!svpeek_ok) return;
        const save::Stats &t = svpeek_st;
        const char *stam = "";
        for (int i = 0; i < save::kStaminaOptCount; i++) if ((uint32_t)SDL_strtoll(save::kStaminaOpts[i].value, nullptr, 10) == t.stamina_bits) stam = save::kStaminaOpts[i].label;
        const mini::string row[][2] = {{"Hearts", num(t.hearts / 4)}, {"Stamina", stam}, {"Rupees", num(t.rupees)}, {"Play time", save::playtime_text(t.playtime)}};
        for (auto &q : row) {
            if (q[1].empty()) continue;
            float fs = d.fs(16);
            d.text(d.reg, fs, {x, y}, pal::dim, q[0]);
            ImVec2 ts = d.measure(d.semi, fs, q[1]);
            d.text(d.semi, fs, {x + w - ts.x, y}, pal::body, q[1]);
            y += d.px(30);
        }
    }

    void sv_build_main() {
        const save::SlotInfo *si = sv_slot();
        if (!si) return;
        // [UIT 0581] one section at a time; a search looks through all three
        const save::Stats &st = sv.stats;
        if (sv.sec == 0 || searching()) {
        sv_heading("Player");
        long long rup = st.rupees;
        sv_num("rupees", "Rupees", "", "", rup, 0, 999999, 1, [this](long long v) { sv.stats.rupees = (uint32_t)v; sv_edited(); }, "", 1, true, st.rupees != sv.stats0.rupees);
        sv_num("hearts", "Hearts", "", "", st.hearts, 4, 160, 4,
               [this](long long v) { sv.stats.hearts = (uint32_t)v; sv_edited(); }, "", 4, true, st.hearts != sv.stats0.hearts);
        {
            mini::vector<mini::string> labels;
            int cur = -1;
            for (int i = 0; i < save::kStaminaOptCount; i++) {
                labels.push_back(save::kStaminaOpts[i].label);
                if ((uint32_t)SDL_strtoll(save::kStaminaOpts[i].value, nullptr, 10) == st.stamina_bits) cur = i;
            }
            sv_choice("stamina", "Stamina", "", "", labels, cur,
                      [this](int c) { sv.stats.stamina_bits = (uint32_t)SDL_strtoll(save::kStaminaOpts[c].value, nullptr, 10); sv_edited(); }, true, st.stamina_bits != sv.stats0.stamina_bits);
        }
        sv_num("battery", "Battery", "", "", (long long)st.battery, 3000, 48000, 1000,
               [this](long long v) { sv.stats.battery = (float)v; sv_edited(); }, "", 1, true, st.battery != sv.stats0.battery);
        sv_num("pony", "Pony points", "", "", st.pony, 0, 999999, 1, [this](long long v) { sv.stats.pony = (uint32_t)v; sv_edited(); }, "", 1, true, st.pony != sv.stats0.pony);
        sv_num("sword", "Weapon slots", "", "", st.sword, 9, 20, 1, [this](long long v) { sv.stats.sword = (uint32_t)v; sv_edited(); }, "", 1, true, st.sword != sv.stats0.sword);
        sv_num("bow", "Bow slots", "", "", st.bow, 5, 14, 1, [this](long long v) { sv.stats.bow = (uint32_t)v; sv_edited(); }, "", 1, true, st.bow != sv.stats0.bow);
        sv_num("shield", "Shield slots", "", "", st.shield, 4, 20, 1, [this](long long v) { sv.stats.shield = (uint32_t)v; sv_edited(); }, "", 1, true, st.shield != sv.stats0.shield);
        {
            SvRow r;
            r.k = SvRow::Link, r.key = "playtime", r.name = "Play time", r.sub = "", r.value = save::playtime_text(st.playtime), r.on = false;
            r.detail = "";
            sv_add(mini::move(r));
        }
        }
        if (sv.sec == 1 || searching()) {
        sv_heading("Abilities");
        for (int a = 0; a < save::ability_count(); a++) {
            char key[24];
            SDL_snprintf(key, sizeof key, "ability:%d", a);
            bool have = sv.file.ability(a);
            sv_toggle(key, save::kAbilityNames[a], "",
                      "", have,
                      [this, a](bool on) { if (sv.file.set_ability(a, on)) sv_edited(); });
        }
        }
        if (sv.sec == 2 || searching()) {
        sv_heading("This save");
        sv_action("discard", "Discard changes", "", "Undo everything since the last save.", [this] { sv_discard(); }, sv.dirty);
        sv_action("backups", "Restore backup", "", "",
                  [this] { sv.backups = save::list_backups(*sv_slot(), sv_backup_dir()); if (sv.backups.empty()) flash("No backups yet"); else sv_page(SP_Backups); });
        sv_action("close", "Close save", "", "", [this] { sv_close(); });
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
            if (p.items.empty() && !searching()) sv_note(1, "Empty");
            for (int i = 0; i < (int)p.items.size(); i++) {
                char key[24];
                SDL_snprintf(key, sizeof key, "entry:%d", i);
                sv_link(key, save::item_label(p.items[i], c), sv_summary(c, p.items[i]), "Edit", "",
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
            r.detail = "";
            r.accept = [this, i] { if (sv_stage()) { sv_dock_on(i); return; } sv.entry = i; sv_page(SP_Item, sv.cat == save::C_ARMOR ? "dye" : ""); };
            sv_cell(mini::move(r));
        }
        if (!p.full()) {
            SvRow r;
            r.k = SvRow::Action, r.key = "add", r.name = "Add item", r.plus = true, r.accent = true;
            r.detail = "";
            r.accept = [this] { sv.pick = 1; sv_page(SP_Pick); };
            sv_cell(mini::move(r));
        } else if (!searching()) sv_note(1, "Inventory full");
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
        if (save::fix_flags(sv.file, sv.cat, *e)) flash("Item swapped");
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
            r.k = SvRow::Link, r.key = "dye", r.name = "Cannot be dyed", r.sub = "", r.on = false;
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
        sv_action("dyeset", "Dye whole set", n > 1 ? plural(n, "piece", "pieces") : mini::string(),
                  "", [this] { sv_dye_set(); }, n > 1);
    }

    void sv_build_item() {
        save::Cat c = sv.cat;
        save::Entry *e = sv_ent();
        if (!e) return;
        const char *id = e->v[0].s.c_str();
        const bool stage = sv_stage();   // [UIT 0598] the dyes, the animations and the views are beside the list of pieces already
        if (c == save::C_ARMOR && !stage) sv_build_dyes(id, *e);
        sv_heading("Details");
        if (c != save::C_HORSE)
            sv_link("id", "Swap item", "", save::item_name(id), "", [this] { sv.pick = 0; sv_page(SP_Pick); }, true), sv_rowpic(sv_entry_pic(c, *e));
        if (sv_equip(c)) {
            sv_num("durability", "Durability", "", "", sv_val(*e, "durability").i, 1, save::max_durability(*e), 1, [this](long long v) { sv_setv("durability", v); });
            sv_enum_row("modifier", "modifier", "Bonus", "", "");
            if (sv_val(*e, "modifier").i != (int64_t)save::hash("None"))
                sv_num("modvalue", "Bonus amount", "", "", sv_val(*e, "modifierValue").i, 1, 2100000000, 1, [this](long long v) { sv_setv("modifierValue", v); });
            if (c != save::C_BOW) {
                mini::string fid = sv_val(*e, "fuseId").s;
                sv_link("fuse", "Fused with", "", fid.empty() ? mini::string("Nothing") : mini::string(save::item_name(fid.c_str())), "",
                        [this] { sv.pick = 2; sv_page(SP_Pick); }, true), sv_rowpic(sv_pic(fid.c_str()));
                if (!fid.empty()) {
                    long long fmx = save::fuse_durability(fid.c_str());
                    long long cur = sv_val(*e, "fuseDurability").i;
                    sv_num("fusedur", "Fused durability", "", "", cur, 1, fmx > cur ? fmx : cur, 1, [this](long long v) { sv_setv("fuseDurability", v); });
                }
            }
            sv_heading("Repair");
            sv_action("restore", "Restore durability", "", "", [this] { if (save::restore_durability(*sv_ent())) sv_edited(sv.cat); }, save::can_restore(*e));
            sv_action("infinite", "Unbreakable", "", "Max durability bonus.", [this] { if (save::set_infinite(*sv_ent())) sv_edited(sv.cat); }, save::can_infinite(*e));
            sv_action("pristine", "Remove decay", "", "", [this] { if (save::restore_pristine(*sv_ent())) sv_edited(sv.cat); }, save::can_pristine(*e));
        } else if (c == save::C_ARMOR) {
            const char *up = save::armor_upgrade(id);
            sv_action("upgrade", "Upgrade", up ? mini::string(save::item_name(up)) : mini::string("Max"),
                      "", [this, up] { if (up) { sv_change_id(up); } }, up != nullptr);
            if (!stage && armor.state() != ArmorView::Off && armor.state() != ArmorView::Missing) {   // [UIT 0588] the viewer, for a controller
                sv_heading("3D view");
                mini::vector<mini::string> labels;
                if (sv.on_link) {
                    for (int i = 0; i < kLinkAnimCount; i++) labels.push_back(kLinkAnims[i].label);
                    sv_choice("anim", "Animation", "", "", labels, sv.anim, [this](int i) { anim_pick(i); follow = true; });
                    svrows.back().accept = [this] { anim_play(); };
                    svrows.back().play = true;
                    labels.clear();
                }
                int n;
                const ViewAt *t = sv_views(&n);
                for (int i = 0; i < n; i++) labels.push_back(t[i].name);
                sv_choice("view", "Camera", "", "", labels, sv.preset, [this](int i) { sv_view(i); sv_refresh(); });
            }
        } else if (sv_qty(c)) {
            bool countable = c != save::C_KEY || save::key_countable(id);
            if (c == save::C_FOOD) {
                sv_num("quantity", "Amount", "", "", sv_val(*e, "quantity").i, 1, save::max_quantity(id), 1, [this](long long v) { sv_setv("quantity", v); });
                sv_num("hearts", "Hearts restored", "", "4 = one heart.", sv_val(*e, "heartsHeal").i, 0, 160, 1, [this](long long v) { sv_setv("heartsHeal", v); });
                sv_enum_row("effect", "effect", "Effect", "", "");
                bool has = sv_val(*e, "effect").i != (int64_t)save::hash("None");
                if (has) {
                    sv_num("level", "Effect strength", "", "", sv_val(*e, "effectMultiplier").i, 0, 999, 1, [this](long long v) { sv_setv("effectMultiplier", v); });
                    sv_num("time", "Effect time", "", "", sv_val(*e, "effectTime").i, 0, 99999, 10, [this](long long v) { sv_setv("effectTime", v); }, " s");
                }
                sv_num("price", "Selling price", "", "", sv_val(*e, "price").i, 0, 9999999, 1, [this](long long v) { sv_setv("price", v); });
                for (int k = 0; k < 5; k++) {
                    char prop[16], key[16];
                    SDL_snprintf(prop, sizeof prop, "recipe%d", k);
                    SDL_snprintf(key, sizeof key, "recipe:%d", k);
                    mini::string ing = sv_val(*e, prop).s;
                    sv_link(key, "Ingredient " + num(k + 1), "", ing.empty() ? mini::string("None") : mini::string(save::item_name(ing.c_str())), "", [this, k] { sv.pick = 3, sv.recipe = k; sv_page(SP_Pick); }, true), sv_rowpic(sv_pic(ing.c_str()));
                }
            } else if (countable) {
                sv_num("quantity", "Amount", "", "", sv_val(*e, "quantity").i, 1, save::max_quantity(id), 1, [this](long long v) { sv_setv("quantity", v); });
            } else {
                SvRow r;
                r.k = SvRow::Link, r.key = "quantity", r.name = "Amount", r.sub = "", r.value = "One", r.on = false;
                sv_add(mini::move(r));
            }
        } else if (c == save::C_HORSE) {
            SvRow r;
            r.k = SvRow::Link, r.key = "hname", r.name = "Name", r.sub = "", r.value = sv_val(*e, "name").s.empty() ? mini::string("Unnamed") : sv_val(*e, "name").s;
            r.detail = "";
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
                sv_num("bond", "Bond", "", "", (long long)f, 0, 100, 1, [this](long long v) { sv_val(*sv_ent(), "bond").f = (float)v; sv_edited(sv.cat); }, "%");
            }
            sv_num("strength", "Strength", "", "", sv_val(*e, "statsStrength").i, 100, 350, 10, [this](long long v) { sv_setv("statsStrength", v); });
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
            sv_heading("Manage");
            bool full = sv.pouch[c].full();
            sv_action("dup", "Duplicate", full ? "Inventory full" : "", "", [this] {
                save::Pouch &p = sv.pouch[sv.cat];
                if (p.full() || !sv_ent()) return;
                save::Entry cp = *sv_ent();
                p.items.push_back(cp);
                sv.entry = (int)p.items.size() - 1;
                flash("Copied");
                sv_edited(sv.cat);
            }, !full);
            sv_action("remove", "Remove", "", "", [this] {
                save::Pouch &p = sv.pouch[sv.cat];
                if (!sv_ent()) return;
                mini::string nm = sv_entry_title();
                confirm("Remove " + nm + "?", "", "Remove", true, [this] {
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
        sv_heading(sv.pick == 1 ? "Add item" : sv.pick == 2 ? "Fuse with" : sv.pick == 3 ? "Ingredient" : "Swap for");
        size_t from = svcells.size();
        for (const auto &it : list) {
            if (searching() && !sv_match(it.second + " " + it.first)) continue;
            SvRow r;
            r.k = SvRow::Pick, r.key = "pick:" + it.first, r.name = it.second;
            bool isc = it.first == cur && sv.pick != 1;
            r.accent = isc;
            size_t kind_end = sv.pick == 2 ? it.second.find(": ") : mini::string::npos;   // "Material: Ruby" fits a box better as "Ruby"
            if (kind_end != mini::string::npos) r.sub = it.second.substr(0, kind_end), r.name = it.second.substr(kind_end + 2);
            if (isc) r.sub = "Current";
            r.pic = sv_pic(it.first.c_str());
            r.detail = "";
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
            if (p.full()) { flash("Inventory full"); return; }
            save::Entry ne = save::make_entry(c, id.c_str());
            if (save::fix_flags(sv.file, c, ne)) flash("Added");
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
            r.k = SvRow::Slot, r.key = key, r.name = b.label, r.sub = "", r.value = "Restore";
            r.detail = "Your current save is backed up first.";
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
        if (tab == TAB_EXTRA) { x_hints(h, r); return; }
        bool open = sv_is_open();
        if (sv_docked()) {   // [UIT 0598]
            h.push_back({G_Change, "Choose", A_Right});
            h.push_back({G_Accept, sv.dk < DK_Set ? "Dye" : "Select", A_Accept});
            h.push_back({G_Back, "Back", A_Back});
            return;
        }
        if (r && r->on && (r->k == SvRow::Num || r->k == SvRow::Choice)) h.push_back({G_Change, "Change", A_Right});
        if (r && r->on && r->accept)
            h.push_back({G_Accept, r->swatch >= 0 ? "Dye" : r->play ? "Play" : r->k == SvRow::Num ? "Type" : r->k == SvRow::Choice ? "Next" : r->k == SvRow::Toggle ? "Toggle" : r->plus ? "Add"
                                   : r->k == SvRow::Action ? "Select" : r->k == SvRow::Pick && sv.page == SP_Pick ? "Choose" : r->k == SvRow::Pick && sv_stage() ? "Select" : "Open", A_Accept});
        if (sv.page == SP_Item && !sv_stage() && sv.cat == save::C_ARMOR && sv_ent() && save::armor_dyeable(sv_ent()->v[0].s.c_str())) h.push_back({G_Reset, "Dye whole set", A_Reset});
        if (open && sv_can_add()) h.push_back({G_Grab, "Add item", A_Grab});
        h.push_back({G_Back, searching() ? "To search" : sv.page == SP_Main || sv.page == SP_Cat ? "Close save" : "Back", A_Back});
        if (open && sv.page == SP_Pick) h.push_back({G_Page, "Page", A_PageNext});   // [UIT 0598] what a button on the page shows is not said again here
        if (!open) h.push_back({G_Play, "Play", A_Play});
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
        const bool stage = sv.page == SP_Cat && sv_stage(), docked = sv_docked();   // [UIT 0598]
        if (docked) foc = false;
        for (int c = 0; c < row.count; c++) {
            const SvRow &r = svcells[row.first + c];
            ImVec2 a, b;
            sv_cell_rect(row, c, rx0, rx1, y0, y1, &a, &b);
            bool f = foc && c == mini::clamp(sv.col, 0, row.count - 1);
            if (live) {
                hit({a.x, mini::max(a.y, ly0)}, {b.x, mini::min(b.y, ly1)}, docked ? -1 : k, [this, k, c] { focus[tab] = k, sv.col = c; sv_accept(items[k].idx); });
                hits.back().col = docked ? -1 : c;
            }
            float cx = (a.x + b.x) / 2;
            ImVec2 fa = {frect.x, frect.y}, fb = {frect.x + frect.z, frect.y + frect.w};
            if (r.swatch >= 0) {   // a dye
                if (f) d.rect(fa, fb, pal::focus, d.px(8)), d.ring(fa, fb);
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
            int en = stage && r.key.rfind("entry:", 0) == 0 ? atoi(r.key.c_str() + 6) : -1;   // [UIT 0598] what he has on
            bool worn = false;
            for (int x : svworn) worn |= x == en;
            d.rect(a, b, worn ? pal::focus : pal::panel, d.px(9));
            if (docked && en == sv.entry) d.ring(a, b);
            else if (worn && !f) d.outline(a, b, pal::teal, d.px(9), d.px(1.25f));
            else if (f) d.rect(fa, fb, pal::focus, d.px(9)), d.ring(fa, fb);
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
        int n;
        const SvSec *t = sv_secs(&n);
        mini::vector<mini::string> names;
        mini::vector<bool> ok;
        for (int i = 0; i < n; i++) names.push_back(t[i].name), ok.push_back(t[i].cat < 0 || sv.pouch_ok[t[i].cat]);
        return strip(names, ok, sv_sec(), sv.page != SP_Pick, x0, x1, y, live, [this](int i) { sv_go(i); });
    }
    float strip(const mini::vector<mini::string> &names, const mini::vector<bool> &oks, int cur, bool lit, float x0, float x1, float y, bool live, mini::function<void(int)> go) {
        int n = (int)names.size();
        float h = d.px(40), fs = d.fs(15), cy = y + h / 2;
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
            if (live) hit(a, b, -1, [go, cur, k] { go(cur + (k ? 1 : -1)); });
        };
        float gw = key_w(0) + key_w(1) + d.px(12), tw = 0;
        for (int i = 0; i < n; i++) tw += d.measure(d.semi, fs, names[i]).x;
        float pad = mini::min(d.px(15), (x1 - x0 - gw - tw) / (n * 2)), x = x0;
        if (lit) key(0, x);
        x += key_w(0) + d.px(4);
        d.rect({x0 - d.px(16), y + h - 1}, {x1, y + h}, pal::line);
        for (int i = 0; i < n; i++) {
            float w = d.measure(d.semi, fs, names[i]).x;
            ImVec2 a = {x, y}, b = {x + w + pad * 2, y + h};
            bool ok = oks[i], hov = live && hovered(a, b);
            if (hov && i != cur) d.rect(a, {b.x, b.y - d.px(4)}, mix(pal::bg, pal::focus, 0.6f), d.px(7));
            d.text(d.semi, fs, {x + pad, cy - d.measure(d.semi, fs, "Ag").y / 2}, i == cur ? pal::text : alpha(hov ? pal::body : pal::dim, ok ? 1.0f : 0.5f), names[i]);
            if (i == cur) d.rect({x + pad, b.y - d.px(3)}, {b.x - pad, b.y}, pal::teal, d.px(1));
            if (live) hit(a, b, -1, [go, i] { go(i); });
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
        mini::string m = sv.dirty ? "Unsaved changes" : "";
        if (m.empty()) return;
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
            d.ring(fa, fb);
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
            float tw = d.px(46), th = d.px(24);
            ImVec2 sa = {cx1 - tw, cy - th / 2}, sb = {cx1, cy + th / 2};
            float &kn = knob[2000000 + idx];
            float to = r.cur ? 1.0f : 0.0f;
            if (!knob.count(-2000001 - idx) || snap) kn = to, knob[-2000001 - idx] = 1;
            kn = ease(kn * 100, to * 100, 18) / 100;
            d.toggle(sa, sb, kn);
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
        if (r.dot) { d.dl->AddCircleFilled({tx + d.px(6), cy}, d.px(6), r.dot, 20), tx += d.px(26); }
        if (r.pic.rfind("photo:", 0) == 0) {   // [UIT 0586] a save's photo, 16:9
            float ph = y1 - y0 - d.px(20), pw = ph * 16 / 9;
            int k = atoi(r.key.c_str() + 5);
            if (k >= 0 && k < (int)sv.slots.size()) sv_photo_box(sv.slots[k], {tx, y0 + d.px(10)}, {tx + pw, y0 + d.px(10) + ph}, d.px(6));
            tx += pw + d.px(18);
        } else if (!r.pic.empty()) { float ps = y1 - y0 - d.px(16); sv_picture(r.pic, r.value, {tx, y0 + d.px(8)}, ps, fade); tx += ps + d.px(12); }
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
        if (tab == TAB_EXTRA) { x_detail(r, x, y, w, y1); return; }
        if (sv.page == SP_Slots && r.key.rfind("slot:", 0) == 0) {   // [UIT 0586]
            int k = atoi(r.key.c_str() + 5);
            if (k >= 0 && k < (int)sv.slots.size()) sv_slot_detail(k, x, y, w);
            return;
        }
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
                float mh = mini::max((y1 - y) - d.px(84), (y1 - y) * 0.6f);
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
            d.text(d.semi, d.fs(17), {x, y}, pal::teal, r.name);
            y += d.px(28);
            if (r.accent) d.text(d.reg, d.fs(15), {x, y}, pal::dim, "Current");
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
        if (!r.on && r.k != SvRow::Slot && r.key != "playtime") badge_flow(bx, y, x, w, "Unavailable", pal::dim, pal::raised);
        if (bx > x) y += d.px(40);
        if (box) {
            if (!r.sub.empty()) y += d.text(d.semi, d.fs(16), {x, y}, pal::teal, r.sub, w) + d.px(10);
            d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, r.detail, w);
            return;
        }
        for (const mini::string *t : {&r.sub, &r.detail}) if (!t->empty()) y += d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, *t, w) + d.px(10);
        if (sv.journal && sv.page == SP_Slots) y = section(x, y, "Note", "The game closed while saving. Start it once before editing.", w, pal::gold);
    }
