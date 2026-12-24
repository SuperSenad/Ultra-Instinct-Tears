    // ================================================================ [UIT 0587] the Extra tab: Hyrule Map, Museum, Autobuild
    // Three pages made of the rows and boxes of the Saves tab (saves_ui.inc), with a large picture in the panel on the right. What
    // they show comes from the save that is chosen (hyrule.cpp) and from the player's game files (gamepics, gametext, armorview).
    // Nothing is written, except a build that the player puts into the save.
    enum XPage { X_Map, X_Museum, X_Builds, X_Pages };
    struct XState {
        int page = X_Map;
        int slot = -1;                      // of sv.slots
        int64_t stamp = 0;                  // when that save was written
        save::Save file;
        bool ok = false;
        Path3 path;
        mini::vector<mini::vector<bool>> found;   // by kind
        // the map
        int layer = L_Surface, marks = 0;   // marks: kMarks
        float cx = 0, cz = 0, zoom = 1;     // what is in the middle (metres), and how close
        bool shown[32] = {true, true, true};
        bool walk = true;                   // his path
        double play_t = -1;                 // when its playback started
        double shot_t = -1;                 // scripts: how far it is, 0 .. 1
        double at = -10;                    // when the map was last drawn, and where
        ImVec2 a, b;
        bool drag = false;
        // the museum
        bool mine = false;                  // only what is in his Compendium
        mini::string model;                 // the one the animations are of
        mini::vector<Build3> builds;
        mini::vector<mini::string> files;
    } xp;

    bool x_map_shown() const { return tab == TAB_EXTRA && xp.page == X_Map && now - xp.at < 0.2 && modal.kind == Modal::None; }
    mini::string x_blurb() const {
        switch (xp.page) {
        case X_Map: return "Where you have been.";
        case X_Museum: return "Everything in the Hyrule Compendium, in 3D.";
        default: return "Your Autobuild creations and the game's schematics, in 3D.";
        }
    }
    float x_list_right(float W) const { return mini::floor(W * (tab == TAB_EXTRA ? xp.page == X_Map ? 0.35f : 0.545f : 0.585f)); }
    float x_strip(float x0, float x1, float y, bool live) {
        return strip({"Hyrule Map", "Museum", "Autobuild"}, {true, true, true}, xp.page, true, x0, x1, y, live, [this](int i) { x_go(i); });
    }
    void x_go(int i) {
        xp.page = (i % X_Pages + X_Pages) % X_Pages;
        xfirst = xp.page == X_Museum;
        query[tab].clear();
        set_sfield(false);
        scroll[tab] = scroll_to[tab] = 0, focus[tab] = 0, sv.col = 0, sv.want_key.clear();
        sv_view(0);
        sv.view.yaw = 0.5f, sv.view.pitch = 0.1f;
        svrise = false, xreplace = -1, xchoose = false;
        build_items(), clamp_focus();
        frect_valid = false, follow = true;
    }

    // ---- the save
    void x_load(int k) {
        xp.slot = k, xp.ok = false, xp.play_t = -1;
        xp.path = Path3(), xp.builds.clear(), xp.found.clear();
        if (k < 0 || k >= (int)sv.slots.size()) return;
        const save::SlotInfo &s = sv.slots[k];
        mini::string b, why;
        xp.stamp = s.mtime;
        xp.ok = save::read_file(s.progress, &b) && xp.file.load(b, &why);
        if (save::read_file(join(s.dir, "footprint.sav"), &b) && path_read(b, &xp.path)) xp.layer = xp.path.layer, xp.cx = xp.path.x, xp.cz = xp.path.z, xp.zoom = 2;
        if (!xp.ok) return;
        int n;
        const MapKind *t = map_kinds(&n);
        for (int i = 0; i < n; i++) { mini::vector<bool> f; map_found(xp.file, t[i], &f); xp.found.push_back(f); }
        builds_read(xp.file, &xp.builds);
    }
    void x_enter() {   // the tab was opened: the newest save, or the one chosen before if it is as it was
        sv_game_files();
        sv_scan();
        int best = -1;
        for (int i = 0; i < (int)sv.slots.size(); i++) if (sv.slots[i].valid && (best < 0 || sv.slots[i].mtime > sv.slots[best].mtime)) best = i;
        if (xp.slot < 0 || xp.slot >= (int)sv.slots.size() || sv.slots[xp.slot].mtime != xp.stamp) x_load(best);
        xp.files.clear(), xfile.clear();   // (a file may have changed under its name)
        SDL_EnumerateDirectory(x_folder().c_str(), [](void *u, const char *, const char *n) {
            size_t l = strlen(n);
            if (l > 4 && !SDL_strcasecmp(n + l - 4, ".cai")) ((mini::vector<mini::string> *)u)->push_back(n);
            return SDL_ENUM_CONTINUE;
        }, &xp.files);
        if (xp.files.size() > 1) qsort(xp.files.data(), xp.files.size(), sizeof(mini::string), [](const void *a, const void *b) { return SDL_strcasecmp(((const mini::string *)a)->c_str(), ((const mini::string *)b)->c_str()); });
    }
    mini::string x_folder() const { return join(dir, "autobuild"); }
    void x_save_row() {
        mini::vector<mini::string> labels;
        mini::vector<int> at;
        int cur = -1;
        for (int i = 0; i < (int)sv.slots.size(); i++) {
            if (!sv.slots[i].valid) continue;
            if (i == xp.slot) cur = (int)at.size();
            labels.push_back(sv.slots[i].label), at.push_back(i);
        }
        if (at.empty()) { sv_note(1, "No saves yet. Play the game and save once."); return; }
        sv_choice("save", "Save", xp.slot >= 0 && xp.slot < (int)sv.slots.size() ? sv.slots[xp.slot].when : mini::string(), "", labels, cur, [this, at](int i) { x_load(at[i]); sv_refresh(); });
    }

    // ---- the rows of the three pages
    static const char *const *x_mark_names(int *n) { static const char *const t[] = {"Found", "Missing nearby", "Missing", "All"}; *n = 4; return t; }
    bool x_mark_on(int kind, int i) const {
        const MapKind *t;
        int n;
        t = map_kinds(&n);
        bool f = kind < (int)xp.found.size() && i < (int)xp.found[kind].size() && xp.found[kind][i];
        if (xp.marks == 0) return f;
        if (xp.marks == 3) return true;
        if (f) return false;
        if (xp.marks == 2) return true;
        float dx = t[kind].spot[i].x - xp.path.x, dz = t[kind].spot[i].z - xp.path.z;
        return dx * dx + dz * dz < 800 * 800;
    }
    void x_layer(int by) { xp.layer = (xp.layer + by + 3) % 3, xp.play_t = -1; sv_refresh(); }
    static ImU32 x_color(int kind) {
        static const ImU32 t[] = {IM_COL32(86, 214, 190, 255), IM_COL32(248, 232, 150, 255), IM_COL32(92, 160, 255, 255), IM_COL32(122, 204, 84, 255), IM_COL32(186, 226, 96, 255),
                                  IM_COL32(120, 200, 255, 255), IM_COL32(230, 230, 224, 255), IM_COL32(196, 150, 104, 255), IM_COL32(110, 176, 214, 255), IM_COL32(224, 74, 104, 255),
                                  IM_COL32(232, 112, 66, 255), IM_COL32(178, 138, 110, 255), IM_COL32(226, 196, 112, 255), IM_COL32(152, 226, 170, 255), IM_COL32(196, 116, 216, 255),
                                  IM_COL32(255, 88, 80, 255), IM_COL32(255, 206, 96, 255), IM_COL32(236, 214, 170, 255), IM_COL32(112, 230, 220, 255), IM_COL32(236, 76, 76, 255), IM_COL32(255, 160, 72, 255)};
        return t[kind % (int)(sizeof t / sizeof *t)];
    }
    void x_build() {
        switch (xp.page) {
        case X_Map: x_build_map(); break;
        case X_Museum: x_build_museum(); break;
        default: x_build_builds(); break;
        }
    }
    void x_build_map() {
        sv_heading("Map");
        x_save_row();
        sv_choice("layer", "Layer", "", "", {"Sky", "Surface", "Depths"}, xp.layer, [this](int i) { x_layer(i - xp.layer); });
        {
            SvRow r;
            r.k = SvRow::Num, r.key = "zoom", r.name = "Zoom", r.value = num((long long)(xp.zoom * 100 + 0.5f)) + "%";
            r.step = [this](int dir, int) { x_zoom(dir > 0 ? 1.25f : 0.8f); sv_refresh(); };
            r.accept = [this] { x_zoom(xp.zoom > 11 ? 0.0001f : 2); sv_refresh(); };
            sv_add(mini::move(r));
        }
        if (!xp.path.step.empty()) {
            sv_toggle("walk", "Your path", "", "", xp.walk, [this](bool on) { xp.walk = on; sv_refresh(); });
            sv_action("play", xp.play_t >= 0 ? "Stop" : "Play your path", "", "", [this] { x_play(); });
        }
        if (!xp.ok) return;
        sv_heading("Markers");
        int n;
        const char *const *mk = x_mark_names(&n);
        mini::vector<mini::string> labels;
        for (int i = 0; i < n; i++) labels.push_back(mk[i]);
        sv_choice("marks", "Show", "", "", labels, xp.marks, [this](int i) { xp.marks = i; sv_refresh(); });
        const MapKind *t = map_kinds(&n);
        for (int i = 0; i < n; i++) {
            int have = 0;
            for (bool b : xp.found[i]) have += b;
            char key[24];
            SDL_snprintf(key, sizeof key, "kind:%d", i);
            size_t before = svrows.size();
            sv_toggle(key, t[i].name, num(have) + " of " + num(t[i].n), "", xp.shown[i], [this, i](bool on) { xp.shown[i] = on; sv_refresh(); });
            if (svrows.size() > before) svrows.back().dot = x_color(i);
        }
        if (!searching()) sv_note(1, "Marker positions: Marc Robledo's savegame editors (MIT license).");
    }
    static int x_book_group(const mini::string &id) {   // as the Compendium sorts them
        auto is = [&](const char *p) { return id.rfind(p, 0) == 0; };
        if (is("Animal_") || is("GameRomHorse")) return 0;
        if (is("Enemy_")) return 1;
        if (is("Weapon_") || id == "NormalArrow") return 3;
        if (is("Item_") || (id.size() > 5 && !strcmp(id.c_str() + id.size() - 5, "Fruit"))) return 2;
        return 4;
    }
    int x_have(const mini::string &id) const {   // in his Compendium
        if (!xp.ok) return 0;
        uint32_t v;
        return xp.file.get_u32(("PictureBookData." + id + ".State").c_str(), &v) && v != save::hash("Unopened");
    }
    void x_build_museum() {
        if (!texts.ready()) { sv_note(1, "Loading\xE2\x80\xA6"); return; }
        const mini::vector<GameText::Book> &b = texts.book();
        if (b.empty()) { sv_note(1, "The museum needs your installed game files."); return; }
        if (!searching()) {
            int have = 0;
            for (const GameText::Book &x : b) have += x_have(x.id);
            sv_choice("mine", "Show", num(have) + " of " + num(b.size()) + " in your Compendium", "", {"Everything", "Your Compendium"}, xp.mine, [this](int i) { xp.mine = i != 0; sv_refresh(); });
        }
        static const char *const names[] = {"Creatures", "Monsters", "Materials", "Equipment", "Treasure"};
        for (int g = 0; g < 5; g++) {
            size_t from = svcells.size();
            for (size_t i = 0; i < b.size(); i++) {
                if (x_book_group(b[i].id) != g || (xp.mine && !x_have(b[i].id))) continue;
                SvRow r;
                r.k = SvRow::Pick, r.key = "book:" + mini::to_string((int)i), r.name = b[i].name, r.pic = "book:" + b[i].id;
                r.accept = [this] { if (anim_count()) anim_play(); };
                sv_cell(mini::move(r));
            }
            if (svcells.size() == from) continue;
            sv_heading(names[g]);
            sv_cells_end(from, 162);
        }
        if (xfirst && !svcells.empty()) xfirst = false, sv.want_key = svcells[0].key;   // opened: on the first one
        if (svcells.empty() && xp.mine && !searching()) sv_note(1, "Your Compendium is empty in this save.");
    }
    void x_build_builds() {
        if (xchoose && xreplace >= 0 && xreplace < (int)xp.builds.size()) {   // [UIT 0590] what goes in its place, without the system's dialog
            sv_heading(("Replace build " + num(xreplace + 1) + " with").c_str());
            if (xp.files.empty()) sv_note(1, "There are no .cai files in the build folder yet.");
            for (int i = 0; i < (int)xp.files.size(); i++) {
                char key[24];
                SDL_snprintf(key, sizeof key, "file:%d", i);
                sv_link(key, xp.files[i].substr(0, xp.files[i].size() - 4), "", "", "", [this, i] { mini::string f = join(x_folder(), xp.files[i]); xchoose = false; x_replace(f); sv_refresh(); });
            }
            sv_action("browse", "Browse\xE2\x80\xA6", "", "", [this] { x_browse(); });
            return;
        }
        x_save_row();
        sv_heading("Your builds");
        if (xp.builds.empty() && !searching()) sv_note(1, "No builds in this save. The game keeps the last ones you made once you have Autobuild.");
        for (int i = 0; i < (int)xp.builds.size(); i++) {
            char key[24];
            SDL_snprintf(key, sizeof key, "build:%d", i);
            sv_link(key, "Build " + num(i + 1), plural((unsigned char)xp.builds[i].cai[9], "part", "parts"), "", "", [this, i] { x_build_menu(i); });
        }
        sv_heading("Files");
        for (int i = 0; i < (int)xp.files.size(); i++) {
            char key[24];
            SDL_snprintf(key, sizeof key, "file:%d", i);
            sv_link(key, xp.files[i].substr(0, xp.files[i].size() - 4), "", "", "", [] {});
        }
        sv_action("folder", "Build folder", "", "Put .cai files here to look at them.", [this] { mini::string p = x_folder(); SDL_CreateDirectory(p.c_str()); open_path(p); });
        for (int k = 0; k < 2; k++) {
            sv_heading(k ? "Yiga schematics" : "Schema stones");
            const MapKind *t;
            int n;
            t = map_kinds(&n);
            for (int j = 0; j < n; j++) {
                if (strcmp(t[j].name, k ? "Yiga schematics" : "Schema stones")) continue;
                for (int i = 0; i < t[j].n; i++) {
                    char key[24];
                    SDL_snprintf(key, sizeof key, "%s:%d", k ? "yiga" : "stone", i);
                    bool f = j < (int)xp.found.size() && xp.found[j][i];
                    sv_link(key, schema_name(k != 0, i), f ? "Found" : "Not found yet", "", "", [] {});
                }
            }
        }
    }

    // ---- a build of the save
    void x_build_menu(int i) {
        if (i >= (int)xp.builds.size()) return;
        confirm("Build " + num(i + 1), "Save it as a file to share or keep, or put a .cai file in its place. Your save is backed up first.", "Save as file", false, [this, i] { x_export(i); });
        modal.alt = "Replace\xE2\x80\xA6";
        modal.on_alt = [this, i] {
            if (!sv_guard()) return;
            xreplace = i, xchoose = true;
            x_enter();
            scroll[tab] = scroll_to[tab] = 0, focus[tab] = 0;
            sv_refresh();
        };
    }
    bool xchoose = false;                   // choosing the file for build xreplace
    bool x_back() { if (!xchoose) return false; int i = xreplace; xchoose = false, xreplace = -1; char k[24]; SDL_snprintf(k, sizeof k, "build:%d", i); sv.want_key = k; sv_refresh(); return true; }
    void x_browse() {
            static const SDL_DialogFileFilter f[] = {{"Autobuild files (cai)", "cai"}};
            SDL_ShowOpenFileDialog([](void *u, const char *const *files, int) {
                App *a = (App *)u;
                if (files && files[0]) { SDL_LockMutex(a->xmu); a->xpicked = files[0]; SDL_UnlockMutex(a->xmu); }
            }, this, win, f, 1, x_folder().c_str(), false);
    }
    int xreplace = -1;
    SDL_Mutex *xmu = SDL_CreateMutex();
    mini::string xpicked;                   // xmu: from the dialog, which may answer on another thread
    void x_export(int i) {
        if (i >= (int)xp.builds.size()) return;
        SDL_CreateDirectory(x_folder().c_str());
        mini::string path, err;
        for (int k = 1; k < 1000; k++) {
            path = join(x_folder(), "Build " + num(k) + ".cai");
            if (!file_exists(path)) break;
        }
        if (!save::write_file_atomic(path, build_file(xp.file, xp.builds[i]), &err)) { message("The file could not be written", err); return; }
        flash("Saved to " + path);
        x_enter();
        sv_refresh();
    }
    void x_poll() {   // once a frame
        if (tab == TAB_EXTRA && xp.page == X_Museum && !xtexts && texts.ready()) xtexts = true, sv_refresh();
        if (xp.play_t >= 0 && now - xp.play_t > kWalk) { xp.play_t = -1; if (tab == TAB_EXTRA) sv_refresh(); }
        mini::string p;
        SDL_LockMutex(xmu);
        p.swap(xpicked);
        SDL_UnlockMutex(xmu);
        if (!p.empty()) xchoose = false, x_replace(p), sv_refresh();
    }
    void x_replace(const mini::string &p) {   // build xreplace of the save becomes this file
        if (xreplace < 0 || xreplace >= (int)xp.builds.size() || xp.slot < 0 || xp.slot >= (int)sv.slots.size()) return;
        mini::string f, why, err, cur;
        const save::SlotInfo &s = sv.slots[xp.slot];
        if (!save::read_file(p, &f) || !build_valid(f)) { message("Nothing was changed", "That file is not an Autobuild creation."); return; }
        if (!sv_guard()) return;
        save::Save now_, chk;
        if (!save::read_file(s.progress, &cur) || cur != xp.file.data) { message("This save has changed", "Open the page again and retry. Nothing was written."); return; }
        now_ = xp.file;
        if (!build_replace(&now_, xp.builds[xreplace].at, f) || !chk.load(now_.data, &why)) { message("Nothing was changed", "The build does not fit in this save."); return; }
        mini::string bp;
        if (!save::make_backup(s, sv_backup_dir(), &bp, &err) || !save::write_file_atomic(s.progress, now_.data, &err)) { message("Nothing was changed", err); return; }
        flash("Build replaced");
        xreplace = -1;
        sv.scanned = false;
        sv_scan();
        x_load(xp.slot);
        sv_refresh();
    }
    bool xtexts = false, xfirst = false;

    // ---- the map
    static constexpr double kWalk = 24;     // seconds for the whole path
    void x_play() { xp.play_t = xp.play_t >= 0 ? -1 : now, xp.walk = true; sv_refresh(); }
    float x_scale() const { return mini::min((xp.b.x - xp.a.x) / 12000, (xp.b.y - xp.a.y) / 10000) * xp.zoom; }   // pixels a metre
    void x_clamp() { xp.cx = mini::clamp(xp.cx, -6000.0f, 6000.0f), xp.cz = mini::clamp(xp.cz, -5000.0f, 5000.0f); }
    void x_map_move(float dx, float dy) { float k = x_scale(); if (k > 0) xp.cx -= dx / k, xp.cz -= dy / k, x_clamp(); }
    void x_zoom(float by) { xp.zoom = mini::clamp(xp.zoom * by, 1.0f, 24.0f); }
    bool x_map_wheel(float n) {
        if (!x_map_shown() || !hovered(xp.a, xp.b)) return false;
        float k = x_scale(), px = mx - (xp.a.x + xp.b.x) / 2, py = my - (xp.a.y + xp.b.y) / 2, wx = xp.cx + px / k, wz = xp.cz + py / k;
        x_zoom(n > 0 ? 1.2f : 1 / 1.2f);
        k = x_scale(), xp.cx = wx - px / k, xp.cz = wz - py / k;   // what is under the pointer stays there
        x_clamp();
        sv_refresh(), follow = false;
        return true;
    }
    void x_tiles(char layer, ImU32 tint) {
        static const int size[5] = {3000, 1500, 840, 300, 135};
        static const char *const file[5] = {"00", "00h", "01", "02", "03"};
        float k = x_scale(), t = 1000 * k, ox = (xp.a.x + xp.b.x) / 2 - xp.cx * k, oz = (xp.a.y + xp.b.y) / 2 - xp.cz * k;
        int lod = 4;
        while (lod > 0 && size[lod] < t * 0.85f) lod--;
        for (int pass = 0; pass < 2; pass++) {
            int l = pass ? lod : 4;       // (the small ones first: something is there at once)
            if (pass && lod == 4) break;
            for (int r = 0; r < 10; r++) for (int c = 0; c < 12; c++) {
                ImVec2 a = {mini::floor(ox + (c - 6) * t), mini::floor(oz + (r - 5) * t)}, b = {mini::floor(ox + (c - 5) * t), mini::floor(oz + (r - 4) * t)};   // (whole pixels: no seams)
                if (b.x < xp.a.x || b.y < xp.a.y || a.x > xp.b.x || a.y > xp.b.y) continue;
                char n[32];
                SDL_snprintf(n, sizeof n, "map:%c_%02d-%02d_%s", layer, c, r, file[l]);
                if (SDL_Texture *x = pics.get(ren, n, nullptr, now)) d.dl->AddImage((ImTextureID)(intptr_t)x, a, b, {0, 0}, {1, 1}, tint);
            }
        }
    }
    void x_map_draw(ImVec2 a, ImVec2 b) {
        xp.a = a, xp.b = b, xp.at = now;
        bool live = modal.kind == Modal::None, pad_dev = dev == Device::Gamepad;
        double part = xp.shot_t >= 0 ? xp.shot_t : xp.play_t >= 0 ? (now - xp.play_t) / kWalk : -1;   // the playback
        const mini::vector<Step3> &p = xp.path.step;
        size_t upto = p.size();
        if (part >= 0 && !p.empty()) {
            float at = (float)mini::clamp(part, 0.0, 1.0) * (p.size() - 1);
            upto = (size_t)at + 1;
            const Step3 &s = p[upto - 1], &e = p[mini::min(upto, p.size() - 1)];
            float f = e.jump ? 0 : at - (upto - 1), x = s.x + (e.x - s.x) * f, z = s.z + (e.z - s.z) * f, q = xp.shot_t >= 0 ? 1 : (float)mini::min(1.0, dt * 4);
            xp.cx += (x - xp.cx) * q, xp.cz += (z - xp.cz) * q, xp.layer = s.layer;
        }
        d.rect(a, b, IM_COL32(9, 15, 18, 255), d.px(10));
        d.dl->PushClipRect(a, b, true);
        if (xp.layer == L_Depths) x_tiles('U', IM_COL32_WHITE);
        else x_tiles('G', xp.layer == L_Sky ? IM_COL32(92, 100, 108, 255) : IM_COL32_WHITE);
        if (xp.layer == L_Sky) x_tiles('S', IM_COL32_WHITE);
        float k = x_scale(), ox = (a.x + b.x) / 2 - xp.cx * k, oz = (a.y + b.y) / 2 - xp.cz * k;
        auto at = [&](float x, float z) { return ImVec2{ox + x * k, oz + z * k}; };
        if (xp.walk && !p.empty()) {
            static const ImU32 col[3] = {IM_COL32(255, 214, 90, 255), IM_COL32(90, 235, 215, 255), IM_COL32(206, 132, 255, 255)};
            for (int pass = 0; pass < 2; pass++) {   // a dark edge, then the line
                ImVec2 l = {};
                bool have = false;
                for (size_t i = 0; i < upto; i++) {
                    const Step3 &s = p[i];
                    if (s.layer != xp.layer) { have = false; continue; }
                    ImVec2 q = at(s.x, s.z);
                    if (have && !s.jump) {
                        if (mini::fabs(q.x - l.x) + mini::fabs(q.y - l.y) < 2.5f && i + 1 < upto) continue;   // (points closer than that change nothing)
                        if (mini::max(q.x, l.x) > a.x && mini::min(q.x, l.x) < b.x && mini::max(q.y, l.y) > a.y && mini::min(q.y, l.y) < b.y)
                            d.dl->AddLine(l, q, pass ? col[xp.layer] : IM_COL32(8, 18, 22, 190), d.px(pass ? 2.4f : 5));
                    }
                    l = q, have = true;
                }
            }
        }
        // the markers of this layer
        int n, hk = -1, hi = -1;
        const MapKind *t = map_kinds(&n);
        float px = pad_dev ? (a.x + b.x) / 2 : mx, py = pad_dev ? (a.y + b.y) / 2 : my;   // [UIT 0590] a controller points with the middle of the map
        float near = pad_dev ? d.px(24) * d.px(24) : d.px(12) * d.px(12), r0 = d.px(mini::clamp(3.2f + xp.zoom * 0.35f, 3.5f, 7.0f));
        if (xp.ok && part < 0)
            for (int i = n - 1; i >= 0; i--) {
                if (!xp.shown[i]) continue;
                for (int j = 0; j < t[i].n; j++) {
                    const MapSpot &s = t[i].spot[j];
                    if (spot_layer(s) != xp.layer || !x_mark_on(i, j)) continue;
                    ImVec2 q = at(s.x, s.z);
                    if (q.x < a.x - r0 || q.y < a.y - r0 || q.x > b.x + r0 || q.y > b.y + r0) continue;
                    bool f = xp.found[i][j];
                    d.dl->AddCircleFilled(q, r0 + d.px(1.6f), IM_COL32(8, 14, 16, 215), 20);
                    if (f) d.dl->AddCircleFilled(q, r0, x_color(i), 20);
                    else d.dl->AddCircle(q, r0 - d.px(0.6f), x_color(i), 20, d.px(1.9f));       // still to find: a ring
                    float dd = (q.x - px) * (q.x - px) + (q.y - py) * (q.y - py);
                    if (live && dd < near) near = dd, hk = i, hi = j;
                }
            }
        // Link
        if (!p.empty() || xp.path.x != 0) {
            ImVec2 q = {};
            bool show = true;
            if (part >= 0) q = at(p[upto - 1].x, p[upto - 1].z);
            else q = at(xp.path.x, xp.path.z), show = xp.layer == xp.path.layer;
            if (show) {
                float w = d.px(8);
                ImVec2 v[4] = {{q.x, q.y - w * 1.35f}, {q.x + w, q.y + w}, {q.x, q.y + w * 0.45f}, {q.x - w, q.y + w}};
                d.dl->AddCircleFilled(q, w * 1.9f, IM_COL32(255, 226, 90, 60), 28);
                d.dl->AddTriangleFilled(v[0], v[1], v[2], IM_COL32(255, 226, 90, 255)), d.dl->AddTriangleFilled(v[0], v[2], v[3], IM_COL32(255, 226, 90, 255));
                d.dl->AddPolyline(v, 4, IM_COL32(30, 24, 8, 255), ImDrawFlags_Closed, d.px(1.4f));
            }
        }
        auto tag = [&](ImVec2 o, const mini::string &l, const mini::string &l2) {
            ImVec2 s1 = d.measure(d.semi, d.fs(14.5f), l), s2 = d.measure(d.reg, d.fs(13), l2);
            float w = mini::max(s1.x, s2.x) + d.px(20), h = s1.y + s2.y + d.px(16);
            o.x = mini::min(o.x, b.x - w - d.px(6)), o.y = mini::min(o.y, b.y - h - d.px(6));
            d.rect(o, {o.x + w, o.y + h}, alpha(pal::bg, 0.94f), d.px(7)), d.outline(o, {o.x + w, o.y + h}, pal::line, d.px(7), d.px(1));
            d.text(d.semi, d.fs(14.5f), {o.x + d.px(10), o.y + d.px(7)}, pal::text, l), d.text(d.reg, d.fs(13), {o.x + d.px(10), o.y + d.px(9) + s1.y}, pal::dim, l2);
        };
        if (pad_dev && part < 0) {
            d.dl->AddCircle({px, py}, d.px(15), IM_COL32(8, 14, 16, 230), 36, d.px(5)), d.dl->AddCircle({px, py}, d.px(15), IM_COL32_WHITE, 36, d.px(2));
            for (int i = 0; i < 4; i++) {
                float dx = i == 0 ? 1.0f : i == 1 ? -1.0f : 0, dy = i == 2 ? 1.0f : i == 3 ? -1.0f : 0;
                for (int e = 0; e < 2; e++) d.dl->AddLine({px + dx * d.px(15), py + dy * d.px(15)}, {px + dx * d.px(23), py + dy * d.px(23)}, e ? IM_COL32_WHITE : IM_COL32(8, 14, 16, 230), d.px(e ? 2 : 5));
            }
        }
        if (hk >= 0) {   // the kind in the singular, and where, as the game shows it
            const MapSpot &s = t[hk].spot[hi];
            char c[64];
            SDL_snprintf(c, sizeof c, "%04d, %04d, %04d", s.x, -s.z, s.y - 105);
            mini::string l = x_one(t[hk].name);
            tag({px + d.px(pad_dev ? 20 : 14), py + d.px(pad_dev ? 18 : 12)}, l + (xp.found[hk][hi] ? "" : " (not found)"), c);
        }
        d.dl->PopClipRect();
        d.outline(a, b, pal::line, d.px(10), d.px(1));
        if (live) hit(a, b, -1, [this] { xp.drag = true, xp.play_t = -1; });
        // the layer, and what moves the map
        static const char *const ln[] = {"Sky", "Surface", "Depths"};
        float x = a.x + d.px(12), y = a.y + d.px(12);
        for (int i = 0; i < 3; i++) {
            ImVec2 ts = d.measure(d.semi, d.fs(14), ln[i]);
            ImVec2 pa = {x, y}, pb = {x + ts.x + d.px(22), y + d.px(32)};
            bool hov = live && hovered(pa, pb), on = xp.layer == i;
            d.rect(pa, pb, on ? pal::teal : hov ? pal::focus : alpha(pal::panel, 0.92f), d.px(8));
            if (!on) d.outline(pa, pb, pal::line, d.px(8), d.px(1));
            d.text(d.semi, d.fs(14), {pa.x + d.px(11), (pa.y + pb.y - ts.y) / 2}, on ? pal::ink : pal::body, ln[i]);
            if (live) hit(pa, pb, -1, [this, i] { x_layer(i - xp.layer); });
            x = pb.x + d.px(6);
        }
        struct { const char *w; int g; } h[3] = {{"Move", 0}, {"Zoom", 1}, {"Layer", 2}};
        int nh = pad_dev ? 3 : 2;
        float hf = d.fs(13), g = d.px(24), in = d.px(7), gap = d.px(16), all = -gap;
        for (int i = 0; i < nh; i++) all += g + in + d.measure(d.reg, hf, h[i].w).x + gap;
        float hx = b.x - d.px(22) - all, hy = b.y - d.px(26);
        d.rect({hx - d.px(12), hy - d.px(16)}, {b.x - d.px(10), hy + d.px(16)}, alpha(pal::panel, 0.92f), d.px(8));
        for (int i = 0; i < nh; i++) {
            if (pad_dev) stick_glyph(hx, hy, i > 0, i == 2 ? "L" : "R"); else mouse_glyph(hx, hy, h[i].g);
            d.text(d.reg, hf, {hx + g + in, hy - d.measure(d.reg, hf, "Ag").y / 2}, pal::dim, h[i].w);
            hx += g + in + d.measure(d.reg, hf, h[i].w).x + gap;
        }
    }
    static mini::string x_one(const char *n) {   // "Shrines": "Shrine"
        static const char *const t[][2] = {{"Froxes", "Frox"}, {"Taluses", "Talus"}, {"Hinoxes", "Hinox"}, {"Koroks to reunite", "Korok to reunite"}, {"Sage's Wills", "Sage's Will"}};
        for (auto &x : t) if (!strcmp(x[0], n)) return x[1];
        mini::string s = n;
        if (!s.empty() && s.back() == 's') s.pop_back();
        return s;
    }

    // ---- the panel on the right
    void x_detail(const SvRow &r, float x, float y, float w, float y1) {
        float o = d.px(20);
        if (xp.page == X_Map) { x_map_draw({x - o, y - o}, {x + w + o, y1 + o}); return; }
        mini::vector<Wear3> wear;
        mini::string title = r.name, sub, text;
        Shown what = M_Creature;
        if (r.key.rfind("book:", 0) == 0 && texts.ready()) {
            int i = atoi(r.key.c_str() + 5);
            if (i < 0 || i >= (int)texts.book().size()) return;
            const GameText::Book &b = texts.book()[i];
            text = b.text;
            sub = x_have(b.id) ? "In your Compendium" : "";
            wear.push_back({b.id, 0});
            what = x_book_group(b.id) <= 1 ? M_Creature : M_Still;
        } else if (xp.page == X_Builds) {
            what = M_Still;
            size_t c = r.key.find(':');
            int i = c == mini::string::npos ? -1 : atoi(r.key.c_str() + c + 1);
            mini::string kind = c == mini::string::npos ? mini::string() : r.key.substr(0, c), data;
            if (kind == "build" && i < (int)xp.builds.size()) data = xp.builds[i].cai;
            if (kind == "file" && i < (int)xp.files.size()) {
                if (xfile != xp.files[i]) xfile = xp.files[i], save::read_file(join(x_folder(), xfile), &xfile_data);
                data = xfile_data;
                if (!build_valid(data)) { d.text(d.semi, d.fs(24), {x, y}, pal::text, title, w); d.text(d.reg, d.fs(15.5f), {x, y + d.px(40)}, pal::dim, "This is not an Autobuild creation.", w); return; }
            }
            char p[96];
            SDL_snprintf(p, sizeof p, "file:Game/BluePrint/CombinedActorInfo/Obj_AutoBuilderDraft%s_%02d.cai", kind == "yiga" ? "Assassin" : "", i);
            if (kind == "yiga" || kind == "stone") data = p;
            sub = r.sub;
            if (!data.empty()) {
                char id[48];
                SDL_snprintf(id, sizeof id, "build:%08x", save::murmur3(data.c_str(), data.size()));
                wear.push_back({id, 0, data});
            }
        }
        if (wear.empty()) {
            y += d.text(d.semi, d.fs(24), {x, y}, pal::text, title, w) + d.px(8);
            if (!r.sub.empty()) y += d.text(d.reg, d.fs(15.5f), {x, y}, pal::dim, r.sub, w) + d.px(8);
            d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, r.detail, w);
            return;
        }
        if (!(xp.model == wear[0].id)) {      // another one: from the front, standing
            xp.model = wear[0].id, xanims.clear(), xanims_of.clear();
            sv.anim = 0, sv.anim_t = -1;
            sv_view(0);
        }
        if (what == M_Creature && !(xanims_of == xp.model) && armor.state() == ArmorView::Ready) {   // what it can do
            mini::vector<AnimName3> all;
            if (armor.anims(xp.model, &all)) {
                xanims_of = xp.model, xanims.clear();
                for (const AnimName3 &a : all) {
                    bool skip = a.frames < 12 || a.frames > 900;
                    for (const char *no : {"Curve", "Slope", "_Add", "Turn", "_Ride", "Rodeo"}) skip |= strstr(a.name.c_str(), no) != nullptr;
                    if (!skip && xanims.size() < 120) xanims.push_back(a);
                }
            }
        }
        float mh = (y1 - y) * (xp.page == X_Museum ? 0.66f : 0.70f);
        if (!sv_model(wear, {x - o, y - o}, {x + w + o, y + mh}, what)) {
            d.rect({x - o, y - o}, {x + w + o, y + mh}, pal::raised, d.px(10));
            if (!r.pic.empty()) { float ps = mini::min(mh * 0.6f, d.px(256)); sv_picture(r.pic, title, {x + (w - ps) / 2, y + (mh - ps) / 2}, ps); }
        } else if (armor.state() == ArmorView::Loading && !r.pic.empty()) {
            float ps = d.px(120);
            sv_picture(r.pic, "", {x + (w - ps) / 2, y + (mh - ps) / 2}, ps, 0.35f);
        }
        y += mh + d.px(18);
        float tw = sub.empty() ? w : w - d.measure(d.reg, d.fs(14.5f), sub).x - d.px(16);
        if (!sub.empty()) d.text(d.reg, d.fs(14.5f), {x + tw + d.px(16), y + d.px(8)}, pal::teal, sub);
        y += d.text(d.semi, d.fs(24), {x, y}, pal::text, title, tw) + d.px(8);
        if (xp.page == X_Builds) {
            mini::vector<mini::string> ps;
            if (armor.parts(wear[0].id, &ps)) {
                for (size_t i = 0; i < ps.size(); i++) {
                    int c = 0;
                    bool seen = false;
                    for (size_t k = 0; k < ps.size(); k++) if (ps[k] == ps[i]) { c++; seen |= k < i; }
                    if (!seen) text += (text.empty() ? "" : ", ") + x_part(ps[i].c_str()) + (c > 1 ? " \xC3\x97" + num(c) : mini::string());
                }
            }
        }
        d.dl->PushClipRect({x, y}, {x + w, y1 + o}, true);
        d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, text, w);
        d.dl->PopClipRect();
    }
    mini::string xfile, xfile_data, xanims_of;
    static mini::string x_part(const char *id) {   // the name of its capsule in the inventory; else the game's own name, readable
        mini::string s = id;
        size_t a = s.rfind("_A_");
        if (a != mini::string::npos) { mini::string c = s.substr(0, a) + "_Capsule" + s.substr(a); const char *n = save::item_name(c.c_str()); if (!(c == n)) return n; }
        const char *n = save::item_name(id);
        if (strcmp(n, id)) return n;
        size_t u = s.find('_');
        if (u != mini::string::npos) s = s.substr(u + 1);
        mini::string o;
        for (size_t i = 0; i < s.size(); i++) {
            char c = s[i];
            if (c == '_') { if (i + 2 >= s.size() || (s[i + 2] == '_' || (s[i + 1] >= '0' && s[i + 1] <= '9'))) break; c = ' '; }
            else if (i && c >= 'A' && c <= 'Z' && s[i - 1] >= 'a') o += ' ';
            o += c;
        }
        return o;
    }

    // ---- buttons
    bool x_key(const Action &a) {
        switch (a.a) {
        case A_PagePrev: case A_PageNext: x_go(xp.page + (a.a == A_PageNext ? 1 : -1)); return true;
        case A_Grab: if (xp.page == X_Museum && anim_count()) anim_pick(sv.anim + 1); return true;
        case A_Reset: if (xp.page == X_Museum && anim_count()) anim_pick(sv.anim - 1); return true;   // [UIT 0590]
        default: return false;
        }
    }
    void x_hints(mini::vector<Hint> &h, const SvRow *r) {
        if (r && r->on && (r->k == SvRow::Num || r->k == SvRow::Choice)) h.push_back({G_Change, "Change", A_Right});
        bool model = r && r->key.rfind("book:", 0) == 0;
        if (model && anim_count()) h.push_back({G_Accept, anim_on() ? "Stop" : "Play animation", A_Accept});   // [UIT 0594] Previous and Next are under the model
        else if (r && r->on && (r->k == SvRow::Toggle || r->k == SvRow::Action || r->key.rfind("build:", 0) == 0 || xchoose)) h.push_back({G_Accept, r->k == SvRow::Toggle ? "Toggle" : r->k == SvRow::Action ? "Select" : xchoose ? "Choose" : "Open", A_Accept});
        h.push_back({G_Back, searching() ? "To search" : "Back", A_Back});
        h.push_back({G_Page, "Section", A_PageNext});
        h.push_back({G_Search, "Search", A_Search});
        h.push_back({G_Play, "Play", A_Play});
    }
