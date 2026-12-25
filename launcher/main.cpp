// Ultra Instinct Tears launcher: edit every ultrainstincttears.cfg setting and start the game, with a controller or mouse and keyboard.
//
// SDL3 + Dear ImGui (draw lists only: the widgets, focus and navigation are this file's own, so left/right can change
// the focused value and every screen works the same with a pad, arrows, or the mouse). The settings come from
// launcher/settings.ini (embedded at build time); ultrainstincttears.cfg is edited line by line so comments, paths and keys
// the launcher does not know are kept. Build: py -3 tools/build_launcher.py (tools/setup.py runs it).
#define SDL_MAIN_HANDLED   // main() below hands over to SDL_RunApp itself: no SDL_main_impl.h needed
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "mini.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_sdlrenderer3.h"
#include "launcher_data.h"
#include "../src/host/input_map.h"
#include "../src/host/modfs.h"
#include "../src/host/game_exit.h"   // [UIT 0294] Restart game
#include "../src/host/uit_playtime.h"   // [UIT 0481] play time on the Play tab
#include "model.h"
#include "notes.h"
#include "platform.h"
#include "save_backup.h"
#include "benchcmp.h"      // [UIT 0572] About > Compare benchmarks
#include "gamepics.h"      // [UIT 0581] the pictures of the Saves tab
#include "gametext.h"      // [UIT 0586] names of places, the Compendium
#include "hyrule.h"        // [UIT 0587] the Extra tab
#include "armorview.h"     // [UIT 0582] and its models
#include "saveedit.h"      // [UIT 0475] the Saves tab
#include "single_instance.h"
#include "ui.h"
#include "unzip.h"          // [UIT 0433] the installer
#include "sha256.h"
#include "newest.h"        // [UIT 0435] the newest release
#include "install_os.h"
#include "cmdline.h"
#include "version.h"       // build/launcher

using namespace ut;

// ---------------------------------------------------------------- input

enum Act {
    A_Up, A_Down, A_Left, A_Right, A_Accept, A_Back, A_Reset, A_TabPrev, A_TabNext, A_PagePrev, A_PageNext,
    A_Play, A_PlayLog, A_Home, A_End, A_JumpTab, A_Shift, A_Char, A_Backspace, A_Done, A_Paste,
    A_Grab, A_ModUp, A_ModDown,   // 0059: Mods tab: pick a mod up (pad Y) / move it (Ctrl+Up / Ctrl+Down)
    A_Search,                     // [UIT 0251] Ctrl+F, / or the pad's View button: the tab's search
};
struct Action { Act a; int n = 0; int repeat = 0; bool fast = false; mini::string ch; };

enum class Device { Keyboard, Gamepad };

enum Glyph { G_Move, G_Change, G_Accept, G_Back, G_Reset, G_Tabs, G_Page, G_Play, G_Shift, G_Done, G_Grab, G_Search };

// ---------------------------------------------------------------- screens

// [UIT 0540] a tab: its own groups first (the common settings), then folded sections of expert groups
// (Performance > Expert tuning, Advanced > Developer tools; settings.ini: section =)
static const char *kTabNames[] = {"Play", "Graphics", "Performance", "Game", "Mods", "Saves", "Advanced", "Extra", "About"};
static const char *kTabKeys[] = {"", "graphics", "performance", "game", "mods", "saves", "advanced", "extra", ""};
static const char *kTabBlurb[] = {"", "", "", "", "", "", "", "", ""};   // [UIT 0597] the title says it
static_assert(sizeof kTabBlurb / sizeof kTabBlurb[0] == sizeof kTabNames / sizeof kTabNames[0], "one blurb per tab");
enum { TAB_PLAY = 0, TAB_MODS = 4, TAB_SAVES = 5, TAB_ADVANCED = 6, TAB_EXTRA = 7, TAB_ABOUT = 8, TAB_COUNT = 9 };

// [UIT 0597] the order the tabs are shown and stepped through (LB / RB, Q / E, 1-9). The four settings pages are one entry in
// the top bar, "Settings", with a column of their own beside the list.
static const int kTabOrder[TAB_COUNT] = {TAB_PLAY, 1, 2, 3, TAB_ADVANCED, TAB_MODS, TAB_SAVES, TAB_EXTRA, TAB_ABOUT};
static const int kSetPages[4] = {1, 2, 3, TAB_ADVANCED};
static bool set_page(int t) { return (t >= 1 && t <= 3) || t == TAB_ADVANCED; }

enum Btn { B_Play, B_PlayLog, B_Recommend, B_ResetAll, B_OpenFolder, B_OpenCfg, B_OpenLogs, B_Quit, B_ResetGroup, B_Update, B_Report,
           B_ModFile, B_ModFolder, B_ModInbox, B_ModAllOn, B_ModAllOff, B_ModOpen, B_Speed,
           B_Bench,      // [UIT 0572] About > Compare benchmarks
           B_Backups,    // [UIT 0347] About > Open save backups
           B_Rebuild,    // [UIT 0389] About > Rebuild the game
           B_GoMods,     // [UIT 0597] on the Play page: open the Mods tab
           B_SearchIn };   // [UIT 0251] "Show the matches in <tab>" (gid = the tab number)

struct Item {
    enum Kind { Row, Group, Heading, Button, Note, Mod, Sv } kind;
    int idx = -1;              // setting index (Row), button id (Button; B_ResetGroup resets the group gid), mod (Mod)
    mini::string label;         // group / heading name
    mini::string gid;           // group id: tab/group (+ when folded)
    float h = 0;               // design units
    bool focusable() const { return kind == Row || kind == Group || kind == Button || kind == Mod || kind == Sv; }
};

struct Modal {
    enum Kind { None, Confirm, Edit, Message, Bind } kind = None;
    mini::string title, body, ok = "OK", cancel;
    mini::vector<mini::pair<mini::string, mini::string>> rows;   // name, change
    mini::function<void()> on_ok, on_alt, on_cancel;          // [UIT 0431] on_cancel: a cancel button that does something
    mini::string alt;                                         // a third button (e.g. "Open log")
    int focus = 0;                                           // button index
    bool danger = false;
    // Edit
    int setting = -1;
    mini::string buf, error, hint;
    mini::function<bool(const mini::string &, mini::string *)> on_text;   // [UIT 0475] a text entry that is not a setting (the Saves tab): true closes the dialog
    int kr = 0, kc = 0;                                      // on-screen keyboard cursor
    bool shift = false;
    float open_t = 0;
    // Bind: waiting for the controller button (bind_pad) or key that setting `setting` should use
    bool bind_pad = false;
    double bind_until = 0;
    // [UIT 0036] a helper is running (update, report): no buttons, the dialog stays; pct >= 0 draws a bar
    bool busy = false;
    float pct = -1;
    // [UIT 0270] the first-run question (which button confirms): alt (2) = Standard, ok (0) = Follow the game
    bool ask_confirm = false;
    // [UIT 0570] one of the first-start questions after it: a list of answers to pick from (focus ids PICK + n)
    struct Pick { mini::string title, text, tag; mini::function<void()> fn; };
    enum { PICK = 10 };
    mini::vector<Pick> picks;
    // [UIT 0377] release notes laid out as headings, paragraphs and lists (the update dialog), the text under them,
    // and the release page (opened by clicking its line, Y on a controller or M on the keyboard)
    mini::vector<ut::NoteBlock> notes;
    mini::string after, link, link_label;
};

static const double kBindSeconds = 8.0;   // a bind dialog with no press closes by itself

static const char *kOskRows[] = {"1234567890-", "qwertyuiop\\", "asdfghjkl:_", "zxcvbnm,./="};
static const char *kOskRowsShift[] = {"!@#$%^&*()+", "QWERTYUIOP|", "ASDFGHJKL;~", "ZXCVBNM<>?'"};
enum { OSK_SPECIAL_ROW = 4 };
static const char *kOskSpecial[] = {"Shift", "Space", "Delete", "Clear", "Paste", "Done"};
// [UIT 0251] the controller's search keyboard: letters, digits and the punctuation setting names use; then a key row
static const char *kSearchRows[] = {"1234567890", "qwertyuiop", "asdfghjkl+", "zxcvbnm-_."};
enum { SOSK_SPECIAL_ROW = 4 };
static const char *kSearchSpecial[] = {"Space", "Delete", "Clear", "Done"};

// [UIT 0540] RecompLauncher (recomplauncher.com) sets RECOMPLAUNCHER=1 for the game and its setup step: it installs and
// updates the game itself, so nothing here may update, replace or repair the files under it (tools/update.py checks it too).
static bool under_recomplauncher() {
    const char *v = SDL_getenv("RECOMPLAUNCHER");
    return v && v[0] == '1' && !v[1];
}

struct App {
    SDL_Window *win = nullptr;
    SDL_Renderer *ren = nullptr;
    Draw d;
    mini::vector<Setting> S;
    mini::map<mini::string, int> by_key;
    CfgFile cfg;
    mini::string dir, exe;
    bool dll = false, exe_found = false;
    LiftFeatures lift;   // [UIT 0070] data/generated/lift-features.ini: what the build-time scan found
    GpuInfo gpu;
    SDL_Time cfg_mtime = 0;
    SDL_Texture *logo = nullptr;   // the icon (assets/uit-256.png) in the top bar
    // [UIT 0597] original drawings (assets/look): the map behind Play, fainter behind the other pages, and lit up (the installer fills it in as it
    // builds), the name large and on one line. Any of them missing: plain colours, and the name as text.
    SDL_Texture *map_night = nullptr, *map_page = nullptr, *map_lit = nullptr, *name_big = nullptr, *name_line = nullptr;
    static constexpr float kNameBig = 1000.0f / 360, kNameLine = 2722.0f / 186;   // their width / height
    SDL_Texture *png(const unsigned char *b, size_t n) {
        SDL_Surface *f = SDL_LoadPNG_IO(SDL_IOFromConstMem(b, n), true);
        SDL_Texture *t = f ? SDL_CreateTextureFromSurface(ren, f) : nullptr;
        SDL_DestroySurface(f);
        return t;
    }
    SDL_Texture *map_png(const unsigned char *b, size_t n) {   // it fills the window: nothing behind it to blend with
        SDL_Texture *t = png(b, n);
        if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
        return t;
    }
    void load_look(bool installer) {
        map_night = map_png(kMapNightPng, kMapNightPngSize), map_page = map_png(kMapPagePng, kMapPagePngSize), name_big = png(kNamePng, kNamePngSize), name_line = png(kNameLinePng, kNameLinePngSize);
        if (installer) map_lit = map_png(kMapLitPng, kMapLitPngSize);
    }
    void drop_look() { for (SDL_Texture *t : {map_night, map_page, map_lit, name_big, name_line}) if (t) SDL_DestroyTexture(t); }
    // A 16:10 picture over [a, b], cut to fill it; x1 < 1 draws only its left part (the rest of the
    // area stays as it is).
    void cover(SDL_Texture *t, ImVec2 a, ImVec2 b, float x0 = 0, float x1 = 1) {
        if (!t) return;
        float w = b.x - a.x, h = b.y - a.y, k = (w / h) / 1.6f, u = k < 1 ? k : 1, v = k < 1 ? 1 : 1 / k, u0 = (1 - u) / 2, v0 = (1 - v) / 2;
        // in tiles: SDL's software renderer (a PC without a working graphics driver) can't draw one this large ("triangle area overflow")
        const int nx = 12, ny = 5;
        for (int j = 0; j < ny; j++) for (int i = 0; i < nx; i++) {
            float fx0 = x0 + (x1 - x0) * i / nx, fx1 = x0 + (x1 - x0) * (i + 1) / nx, fy0 = (float)j / ny, fy1 = (float)(j + 1) / ny;
            d.dl->AddImage((ImTextureID)(intptr_t)t, {mini::floor(a.x + w * fx0), mini::floor(a.y + h * fy0)}, {mini::floor(a.x + w * fx1), mini::floor(a.y + h * fy1)},
                           {u0 + u * fx0, v0 + v * fy0}, {u0 + u * fx1, v0 + v * fy1});
        }
    }
    // The name on one line, h tall and centred on cy; returns its width.
    float name_text(float x, float cy, float h, bool draw = true) {
        if (!name_line) {
            float fs = d.fs(16);
            if (draw) d.text(d.semi, fs, {x, cy - d.measure(d.semi, fs, "U").y / 2}, pal::text, "Ultra Instinct Tears");
            return d.measure(d.semi, fs, "Ultra Instinct Tears").x;
        }
        if (draw) d.dl->AddImage((ImTextureID)(intptr_t)name_line, {x, cy - h / 2}, {x + h * kNameLine, cy + h / 2});
        return h * kNameLine;
    }
    mini::string start_toast;      // shown on the first frame (the settings file moved to its new name)

    int tab = TAB_PLAY;
    // [UIT 0251] search: each settings tab keeps its own query (switching tabs keeps them; the field itself lets go)
    mini::string query[TAB_COUNT];
    bool sfield = false;               // the search field has the focus (typing goes to it); not an item
    bool sosk = false;                 // the controller's search keyboard is open (in the detail panel; implies sfield)
    int skr = 1, skc = 0;              // its cursor
    int eat_slash = 0;                 // the '/' that opened the field must not be typed into it
    int smatch = 0, sother[TAB_COUNT] = {};   // matches on this tab / on the others
    int last_stab = 1;                 // View on Play / About opens the last settings tab's search
    mini::vector<SearchText> stext;    // per setting, built once
    mini::vector<mini::string> swords; // this tab's query words (empty: not searching)
    int focus[TAB_COUNT] = {};
    float scroll[TAB_COUNT] = {}, scroll_to[TAB_COUNT] = {};
    mini::set<mini::string> expanded;
    mini::vector<Item> items;
    Device dev = Device::Keyboard;
    Modal modal;
    mini::vector<Action> actions;

    // feedback
    double now = 0, dt = 0;
    double save_at = -1, saved_at = -100;
    mini::string save_error, toast;
    double toast_at = -100;
    bool snap = false;                 // scripted screenshots: no easing
    ImVec4 frect = {0, 0, 0, 0};       // the animated focus highlight (x, y, w, h)
    bool frect_valid = false;
    float tab_x = 0, tab_w = 0;        // animated tab underline
    mini::map<int, float> knob;         // toggle switch positions
    int drag = -1;                     // setting being dragged with the mouse
    bool mouse_moved = false;
    bool quit = false;

    // the game
    Game game;
    bool running = false;
    double game_started = 0;   // [UIT 0294] when Play started it (now): a restart asked at once is not followed
    bool fake_running = false;   // [UIT 0304] script gamerunning:1: the launcher as while the game runs (no game started)
    mini::string last_log, last_run;

    // held directions on the pad (repeat)
    int held = -1;
    double held_next = 0;
    int held_count = 0;
    int stick_dir = -1;
    bool trig_down[2] = {};
    bool pad_connected = false;        // a controller is open (bindings, names on the key caps)

    // ---------------------------------------------------------------- values
    int idx(const char *key) const { auto it = by_key.find(key); return it == by_key.end() ? -1 : it->second; }

    mini::optional<mini::string> raw(int i) const {
        const Setting &s = S[i];
        auto r = cfg.get(s.key);
        if (!r && !s.alias.empty()) r = cfg.get(s.alias);
        if (!r && s.key == "TOTK_UPSCALER") {          // older files only have TOTK_FSR=1
            int f = idx("TOTK_FSR");
            if (f >= 0 && read_value(S[f], cfg.get("TOTK_FSR")).b) r = mini::string("fsr");
        }
        return r;
    }
    Value val(int i) const { return read_value(S[i], raw(i)); }
    bool modified(int i) const { return !same(S[i], val(i), default_value(S[i])); }
    mini::string tok(int i) const { return token(S[i], val(i)); }
    mini::string shown(int i) const { return display(S[i], val(i)); }

    // [UIT 0270] Game > Controller > Confirm button (menus) (TOTK_UI_CONFIRM): which face button confirms here and in the
    // overlay. By position, as SDL reports them: standard = the bottom (south) button confirms and the right (east) one
    // goes back; game = the right one confirms and the bottom one goes back, as in the game. Names follow the controller.
    bool confirm_game() const { int i = idx("TOTK_UI_CONFIRM"); return i >= 0 && tok(i) == "game"; }
    int ok_button() const { return confirm_game() ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH; }
    int back_button() const { return confirm_game() ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST; }
    static mini::string face_name(const char *pos) {   // a generic controller is named like an Xbox one (A B X Y)
        if (pad_family != PadFamily::Generic) return pad_label(pos);
        return !strcmp(pos, "south") ? "A" : !strcmp(pos, "east") ? "B" : !strcmp(pos, "west") ? "X" : "Y";
    }
    mini::string ok_name() const { return face_name(confirm_game() ? "east" : "south"); }
    mini::string back_name() const { return face_name(confirm_game() ? "south" : "east"); }

    // [UIT 0304] when a change takes effect: the row tag ("restart": not changeable in the in-game overlay) and what a
    // change made while the game runs does (the game reads ultrainstincttears.cfg only when it starts)
    // [UIT 0389] rebuild = yes: tagged "rebuild"; only About > Rebuild the game puts a change into the game
    static mini::string applies_tag(const Setting &s) {
        return s.rebuild ? "rebuild" : s.applies == Applies::Restart ? "restart" : s.applies == Applies::Setup ? "setup" : "";
    }
    static mini::string running_note(const Setting &s) {
        if (s.rebuild) return "Takes effect after the game is rebuilt (About > Rebuild the game)";
        if (s.applies == Applies::Live) return "Takes effect after restarting the game (the in-game overlay changes it now)";
        if (s.applies == Applies::Setup) return "Takes effect the next time the game is built";
        return "Takes effect after restarting the game";
    }

    void set(int i, const Value &v) {
        const Setting &s = S[i];
        if (running && s.applies != Applies::Launcher) flash(running_note(s));
        cfg.set(s.key, write_value(s, v));
        if (s.rebuild && !running && built_known)   // [UIT 0389] said at once; the notice at the bottom stays until rebuilt
            flash(rebuild_differs(i) ? "This change needs the game to be rebuilt: About > Rebuild the game"
                                     : "Back to how the game was built: no rebuild needed for this one");
        if (!s.alias.empty()) cfg.set(s.alias, mini::nullopt);
        if (s.key == "TOTK_UPSCALER") {                 // keep the FSR 1 switch in step for builds without DLSS
            mini::string u = token(s, v);
            cfg.set("TOTK_FSR", u == "fsr" ? mini::optional<mini::string>("1") : mini::nullopt);
        }
        if (s.key == "TOTK_FSR" && !v.b && cfg.get("TOTK_UPSCALER") == mini::optional<mini::string>("fsr"))
            cfg.set("TOTK_UPSCALER", mini::nullopt);
        if (s.key == "TOTK_MODS" || s.key == "TOTK_MODS_DIR") mods_dirty = true;   // the Mods list shows it: rebuilt next frame
        if (s.key.find("TOTK_CHEAT_") == 0 && tab == TAB_MODS) build_items();   // [UIT 0175] Disable Mods counts the cheats
        save_at = now + 0.25;
    }

    // [UIT 0070] the build-time scan did not find this setting's game code: shown greyed out with the reason and not
    // changeable (reset to the default still works, so a value from an older build can be cleared)
    bool locked(int i) const { return !lift_unavailable(S[i], lift).empty(); }

    bool active(int i) const {
        const Setting &s = S[i];
        if (s.key == "TOTK_DLSS_MODE" && !dll) return false;
        if (!lift_unavailable(s, lift).empty()) return false;
        if (s.needsKey.empty()) return true;
        int j = idx(s.needsKey.c_str());
        if (j < 0) return true;
        mini::string t = tok(j);
        return mini::find(s.needsVals.begin(), s.needsVals.end(), t) != s.needsVals.end();
    }

    mini::string needs_note(int i) const {
        const Setting &s = S[i];
        if (s.key == "TOTK_DLSS_MODE" && !dll) return "Unavailable: nvngx_dlss.dll or sl.interposer.dll is not next to UltraInstinctTears.exe";
        mini::string why = lift_unavailable(s, lift);
        if (!why.empty()) return why;
        int j = idx(s.needsKey.c_str());
        if (j < 0) return {};
        mini::string labels;
        for (size_t k = 0; k < s.needsVals.size(); k++) {
            if (k) labels += k + 1 == s.needsVals.size() ? " or " : ", ";
            labels += display_token(S[j], s.needsVals[k]);
        }
        return "Applies when " + S[j].name + " is " + labels;
    }

    bool choice_ok(int i, int c) const {
        return !(S[i].key == "TOTK_UPSCALER" && S[i].choices[c].value == "dlss" && !dll);
    }

    bool want_dlss() const { return dll && (gpu.rtx || gpu.name.empty()); }

    Value recommended(int i) const {
        const Setting &s = S[i];
        if (s.key == "TOTK_UPSCALER") return read_value(s, mini::string(want_dlss() ? "dlss" : "fsr"));
        if (s.recommended == "-") return default_value(s);
        return read_value(s, s.recommended);
    }

    // Left/right on a value; dir -1 or +1. Returns true when it changed.
    bool step(int i, int dir, int repeat, bool fast) {
        const Setting &s = S[i];
        if (s.key == "TOTK_DLSS_MODE" && !dll) return false;
        if (locked(i)) return false;
        Value v = val(i), before = v;
        switch (s.type) {
        case Type::Bool: v.b = dir > 0; break;
        case Type::Choice: {
            if (v.kind == Value::Custom) { v = default_value(s); break; }
            int n = (int)s.choices.size(), c = v.index;
            do c += dir; while (c >= 0 && c < n && !choice_ok(i, c));
            if (c < 0 || c >= n) return false;
            v.index = c;
            break;
        }
        case Type::Int:
        case Type::Float: {
            if (v.kind == Value::Custom) { v = default_value(s); break; }
            if (v.kind == Value::Auto) {
                if (dir < 0) return false;
                v.kind = Value::Normal, v.num = s.min;
                break;
            }
            double mult = fast ? 10 : repeat > 30 ? 10 : repeat > 12 ? 4 : 1;
            double range = s.max - s.min;
            if (range / s.step > 400 && repeat > 30) mult = mini::max(mult, mini::floor(range / s.step / 40));
            double nv = v.num + dir * s.step * mult;
            if (nv < s.min - 1e-9) {
                if (!s.autoLabel.empty() || s.def == "-") { v.kind = Value::Auto; break; }
                nv = s.min;
            }
            nv = mini::min(nv, s.max);
            nv = s.min + mini::round((nv - s.min) / s.step) * s.step;
            if (nv == v.num) return false;
            v.num = nv;
            break;
        }
        case Type::Text: case Type::Pad: case Type::Key: return false;
        }
        if (same(s, v, before) && v.kind == before.kind) return false;
        set(i, v);
        return true;
    }

    // ---------------------------------------------------------------- layout model
    void build_items() {
        mini::string svkeep = sv_rows_tab() && sv.want_key.empty() ? sv_focus_key() : mini::string();   // [UIT 0475] keep the row
        items.clear();
        swords = search_tab(tab) ? search_words(query[tab]) : mini::vector<mini::string>();
        if (sv_rows_tab()) {   // [UIT 0475] the save editor: its own pages; the search filters them
            if (!svkeep.empty()) sv.want_key = svkeep;
            sv_build_items();
            return;
        }
        if (!swords.empty()) { build_search_items(); return; }
        if (tab == TAB_PLAY) {
            // [UIT 0597] left: Play and three small buttons; right: the settings changed most, as rows that work as in the settings
            for (int b : {B_Play, B_PlayLog, B_OpenFolder, B_Quit}) items.push_back({Item::Button, b, "", "", 0});
            for (const char *k : {"TOTK_UPSCALER", "TOTK_FULLSCREEN", "TOTK_FPS"})
                if (int i = idx(k); i >= 0) items.push_back({Item::Row, i, "", "", 0});
            for (int b : {B_GoMods, B_Recommend, B_ResetAll}) items.push_back({Item::Button, b, "", "", 0});
            return;
        }
        if (tab == TAB_ABOUT) {
            for (int b : {B_OpenFolder, B_OpenCfg, B_OpenLogs, B_Backups, B_Update, B_Rebuild, B_Report, B_Speed, B_Bench}) items.push_back({Item::Button, b, "", "", 0});
            return;
        }
        if (tab == TAB_MODS) {   // 0059: install, the load order (highest first), then the Mods settings
            if (mods.nmods || !cheats_on_now().empty() || !cheats_before_disable().empty()) {   // [UIT 0062] first and obvious: the whole game unmodified in one press, and back ([UIT 0175] cheats too)
                items.push_back({Item::Heading, -1, "Play the unmodified game", "mods/vanilla", 46});
                items.push_back({Item::Button, B_ModAllOff, "", "mods/vanilla", 62});
            }
            items.push_back({Item::Heading, -1, "Install", "mods/install", 46});
            for (int b : {B_ModFile, B_ModFolder, B_ModInbox}) items.push_back({Item::Button, b, "", "mods/install", 62});
            items.push_back({Item::Heading, -1, "Load order: a higher mod wins a file both change", "mods/order", 46});
            if (!mods_on()) items.push_back({Item::Note, 1, "", "mods/order", 56});
            if (!mods.nmods) items.push_back({Item::Note, 0, "", "mods/order", 84});
            for (int k = 0; k < mods.nmods; k++) items.push_back({Item::Mod, k, "", "mods/order", 76});
            if (mods.nmods) items.push_back({Item::Button, B_ModAllOn, "", "mods/order", 62});
            items.push_back({Item::Button, B_ModOpen, "", "mods/order", 62});
            emit_groups("");
            return;
        }
        // Groups in the order the schema first names them (folded or not), except that a folded "X+" always sits right
        // after its visible "X"; a group's settings stay together even when the schema interleaves them.
        // Settings with a section= come after the tab's own groups, under one collapsible heading per section.
        mini::vector<mini::string> secs;
        mini::map<mini::string, const Setting *> sec_first;
        for (int i = 0; i < (int)S.size(); i++)
            if (S[i].tab == kTabKeys[tab] && !S[i].section.empty() && !sec_first.count(sec_gid(S[i])))
                secs.push_back(sec_gid(S[i])), sec_first[sec_gid(S[i])] = &S[i];
        emit_groups("");
        for (const mini::string &sg : secs) {
            items.push_back({Item::Group, -1, section_label(sg), sg, 84});   // [UIT 0540] a section: a taller two-line header
            if (expanded.count(sg)) emit_groups(sec_first[sg]->section);
        }
    }

    void emit_groups(const mini::string &section) {
        mini::vector<mini::string> order;
        mini::map<mini::string, mini::vector<int>> members;
        mini::map<mini::string, const Setting *> first;
        for (int i = 0; i < (int)S.size(); i++) {
            if (S[i].tab != kTabKeys[tab] || S[i].section != section) continue;
            mini::string g = gid(S[i]);
            if (!members.count(g)) order.push_back(g), first[g] = &S[i];
            members[g].push_back(i);
        }
        mini::vector<mini::string> sorted;   // schema order; a folded "X+" moves up to sit right after its visible "X"
        for (const mini::string &g : order)
            if (!first[g]->groupFolded) {
                sorted.push_back(g);
                if (members.count(g + "+")) sorted.push_back(g + "+");
            } else if (!members.count(g.substr(0, g.size() - 1)))
                sorted.push_back(g);
        for (const mini::string &g : sorted) {
            const Setting &s = *first[g];
            bool open = true;
            if (s.groupFolded) {
                open = expanded.count(g) > 0;
                // "Controller+" after "Controller": the folded part reads "More controller settings"
                mini::string label = s.group;
                if (members.count(g.substr(0, g.size() - 1))) {
                    mini::string low = lc_first(s.group);
                    if (low.size() > 2 && low.back() == 's' && low[low.size() - 2] != 's') low.pop_back();   // "Shaders": "More shader settings"
                    label = "More " + low + " settings";
                }
                items.push_back({Item::Group, -1, label, g, 58});
            } else
                items.push_back({Item::Heading, -1, s.group, g, 46});
            if (open) {
                for (int i : members[g]) items.push_back({Item::Row, i, "", g, 72});
                if (is_bind(members[g][0])) items.push_back({Item::Button, B_ResetGroup, "", g, 58});
            }
        }
    }

    bool is_bind(int i) const { return S[i].type == Type::Pad || S[i].type == Type::Key; }

    static mini::string gid(const Setting &s) {
        return s.tab + "/" + (s.section.empty() ? "" : s.section + "/") + s.group + (s.groupFolded ? "+" : "");
    }
    static mini::string sec_gid(const Setting &s) { return "sec:" + s.tab + "/" + s.section; }
    static bool is_sec(const mini::string &g) { return g.size() > 4 && g.compare(0, 4, "sec:") == 0; }
    mini::string section_label(const mini::string &sg) const {
        mini::string n = sg.substr(sg.rfind('/') + 1);
        // [UIT 0540] what a folded section holds, in its heading
        return n == "Expert tuning" ? "Expert tuning: threads, GPU recording, memory copies, game code"
             : n == "Developer tools" ? "Developer tools: profiling, logging, capture, tracing" : n;
    }

    int group_count(const mini::string &g, int *changed, mini::vector<int> *members = nullptr) const {
        int n = 0;
        *changed = 0;
        for (int i = 0; i < (int)S.size(); i++)
            if (gid(S[i]) == g || (is_sec(g) && !S[i].section.empty() && sec_gid(S[i]) == g)) {
                n++;
                *changed += modified(i);
                if (members) members->push_back(i);
            }
        return n;
    }

    void clamp_focus() {
        int &f = focus[tab];
        if (items.empty()) { f = 0; return; }
        f = mini::clamp(f, 0, (int)items.size() - 1);
        if (!items[f].focusable()) move_focus(1, false);
    }

    void move_focus(int dir, bool wrap) {
        int &f = focus[tab], n = (int)items.size();
        if (!n) return;
        int g = f;
        for (int k = 0; k < n; k++) {
            g += dir;
            if (g < 0 || g >= n) {
                if (!wrap) return;
                g = (g + n) % n;
            }
            if (items[g].focusable()) { f = g; return; }
        }
    }

    void page(int dir) {   // to the first row of the next/previous group
        int &f = focus[tab], n = (int)items.size();
        if (!n) return;
        auto starts = [&](int g) { return items[g].kind == Item::Group || items[g].kind == Item::Heading; };
        int cur = f;                                   // the group the focus is in
        while (cur > 0 && !starts(cur)) cur--;
        int g = cur + dir;
        while (g >= 0 && g < n && !starts(g)) g += dir;
        if (g < 0) g = 0;
        if (g >= n) g = n - 1;
        f = g;
        if (!items[f].focusable()) move_focus(1, false);
    }

    // ---------------------------------------------------------------- [UIT 0251] search
    static bool search_tab(int t) { return t != TAB_PLAY && t != TAB_ABOUT; }
    bool searching() const { return !swords.empty(); }
    int first_focusable() const {
        for (int k = 0; k < (int)items.size(); k++) if (items[k].focusable()) return k;
        return -1;
    }
    int last_focusable() const {
        for (int k = (int)items.size() - 1; k >= 0; k--) if (items[k].focusable()) return k;
        return -1;
    }
    // Only the matching rows, under one heading per group ("CPU" and its folded "CPU+" read as one), the group with
    // the best match first, the best match first inside it. Folding (`expanded`) is not touched, so clearing the
    // search brings every group back as it was.
    void build_search_items() {
        if (stext.size() != S.size()) { stext.clear(); for (auto &st : S) stext.push_back(search_text(st)); }
        smatch = 0;
        for (int t = 0; t < TAB_COUNT; t++) sother[t] = 0;
        mini::vector<mini::pair<int, int>> found;   // setting, score
        for (int i = 0; i < (int)S.size(); i++) {
            int sc = search_score(stext[i], swords);
            if (!sc) continue;
            for (int t = 1; t < TAB_ABOUT; t++)
                if (S[i].tab == kTabKeys[t]) { if (t == tab) found.push_back({i, sc}); else sother[t]++; }
        }
        if (tab == TAB_MODS) {   // installed mods by name, then the Mods settings
            bool head = false;
            for (int k = 0; k < mods.nmods; k++)
                if (search_score(search_text_name(mod_title(k)), swords)) {
                    if (!head) items.push_back({Item::Heading, -1, "Installed mods", "mods/order", 46}), head = true;
                    items.push_back({Item::Mod, k, "", "mods/order", 76});
                    smatch++;
                }
        }
        struct G { mini::string key, label; int best = 0; mini::vector<mini::pair<int, int>> rows; };
        mini::vector<G> gs;
        for (auto &h : found) {
            const Setting &st = S[h.first];
            mini::string k = st.section + "/" + st.group;
            size_t g = 0;
            while (g < gs.size() && gs[g].key != k) g++;
            if (g == gs.size()) {
                G n;
                n.key = k, n.label = st.section.empty() ? st.group : st.section + "  \xC2\xB7  " + st.group;
                gs.push_back(n);
            }
            gs[g].best = mini::max(gs[g].best, h.second);
            auto &r = gs[g].rows;
            size_t p = 0;
            while (p < r.size() && r[p].second >= h.second) p++;   // by score, schema order among equals
            r.insert(r.begin() + p, h);
        }
        for (size_t a = 1; a < gs.size(); a++)   // groups by their best match (stable)
            for (size_t b = a; b > 0 && gs[b].best > gs[b - 1].best; b--) { G t = gs[b]; gs[b] = gs[b - 1]; gs[b - 1] = t; }
        for (auto &g : gs) {
            items.push_back({Item::Heading, -1, g.label, "search", 46});
            for (auto &r : g.rows) items.push_back({Item::Row, r.first, "", gid(S[r.first]), 72});
            smatch += (int)g.rows.size();
        }
        if (!smatch) {
            items.push_back({Item::Note, 2, "", "search", 84});
            for (int t = 1; t < TAB_ABOUT; t++)
                if (sother[t]) items.push_back({Item::Button, B_SearchIn, "Show " + plural(sother[t], "match", "matches") + " in " + kTabNames[t], mini::to_string(t), 62});
        }
    }
    void set_sfield(bool on) {
        if (!on) sosk = false;
        if (on == sfield) return;
        sfield = on;
        if (on) sv.dock = false;   // [UIT 0598]
        if (win) {
            if (on) SDL_StartTextInput(win);
            else if (modal.kind != Modal::Edit) SDL_StopTextInput(win);
        }
    }
    // after the query changed: rebuild, first result focused, list from the top. Clearing it puts the focus back on
    // the setting that was focused (or its folded group) so the full list opens where the search left off.
    void search_changed() {
        int keep = -1;
        if (!items.empty() && items[focus[tab]].kind == Item::Row) keep = items[focus[tab]].idx;
        build_items();
        if (!searching() && keep >= 0) focus_setting(keep);
        else {
            int f0 = first_focusable();
            focus[tab] = f0 < 0 ? 0 : f0;
            scroll_to[tab] = 0;
        }
        follow = true;
        frect_valid = false;
    }
    void focus_setting(int i) {
        const Setting &st = S[i];
        int k = -1;
        for (int j = 0; j < (int)items.size() && k < 0; j++) if (items[j].kind == Item::Row && items[j].idx == i) k = j;
        for (int j = 0; j < (int)items.size() && k < 0; j++) if (items[j].kind == Item::Group && items[j].gid == gid(st)) k = j;
        for (int j = 0; j < (int)items.size() && k < 0; j++) if (items[j].kind == Item::Group && !st.section.empty() && items[j].gid == sec_gid(st)) k = j;
        if (k >= 0) focus[tab] = k;
        clamp_focus();
    }
    void search_set(const mini::string &q) {
        if (q == query[tab]) return;
        query[tab] = q;
        search_changed();
    }
    void search_type(const mini::string &c) {
        mini::string q = query[tab];
        for (char ch : c) if ((unsigned char)ch >= 0x20 && ch != 0x7f && q.size() < 64) q += ch;
        search_set(q);
    }
    void search_backspace(bool word = false) {
        mini::string q = query[tab];
        if (word) {   // Ctrl+Backspace: the last word
            while (!q.empty() && q.back() == ' ') q.pop_back();
            while (!q.empty() && q.back() != ' ') q.pop_back();
        } else if (!q.empty()) {
            size_t n = q.size() - 1;
            while (n > 0 && ((unsigned char)q[n] & 0xC0) == 0x80) n--;
            q.erase(n);
        }
        search_set(q);
    }
    void search_paste() {
        char *t = SDL_GetClipboardText();
        if (!t) return;
        mini::string c = t;
        SDL_free(t);
        for (auto &ch : c) if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
        search_type(c);
    }
    void open_search() {   // Ctrl+F, / or View: Play and About have no settings, so their search is the last settings tab's
        if (!search_tab(tab)) switch_tab(last_stab);
        set_sfield(true);
        if (dev == Device::Gamepad) sosk = true;
        follow = true;
    }
    void search_results() {   // from the field to the first result (stays in the field when nothing matches)
        int f0 = first_focusable();
        if (f0 < 0) return;
        set_sfield(false);
        focus[tab] = f0;
        follow = true;
    }
    void search_go(int t) {   // "Show N matches in <tab>": the same words there
        mini::string q = query[tab];
        set_sfield(false);
        query[t] = q;
        switch_tab(t);
        search_changed();
    }
    void handle_search_field(const Action &a) {
        switch (a.a) {
        case A_Char: search_type(a.ch); break;
        case A_Backspace: search_backspace(a.n == 1); break;
        case A_Reset: search_backspace(); break;
        case A_Paste: search_paste(); break;
        case A_Back:   // Esc / B: clear, then leave
            if (!query[tab].empty()) search_set("");
            else set_sfield(false);
            break;
        case A_Accept: case A_Search:
            if (dev == Device::Gamepad) sosk = true;
            else if (a.a == A_Accept) search_results();
            break;
        case A_Down: case A_Done: search_results(); break;
        case A_Up:   // wraps, as Up on the first row comes here
            if (a.repeat == 0) { int l = last_focusable(); if (l >= 0) { set_sfield(false); focus[tab] = l; follow = true; } }
            break;
        case A_Left: case A_Right:   // [UIT 0598] to the column on the left
            if (pad_on() && set_page(tab) && !a.repeat) set_sfield(false), rail = true;
            break;
        case A_TabPrev: case A_TabNext: case A_JumpTab: case A_PagePrev: case A_PageNext: case A_Home: case A_End:
        case A_Play: case A_PlayLog:
            set_sfield(false);
            handle(a);
            break;
        default: break;
        }
    }
    void search_key() {   // A on the search keyboard
        if (skr < SOSK_SPECIAL_ROW) { search_type(mini::string(1, kSearchRows[skr][skc])); return; }
        switch (skc) {
        case 0: search_type(" "); break;
        case 1: search_backspace(); break;
        case 2: search_set(""); break;
        case 3: search_results(); if (sfield) sosk = false; break;
        }
    }
    void handle_search_osk(const Action &a) {
        int cols = skr == SOSK_SPECIAL_ROW ? 4 : 10;
        switch (a.a) {
        case A_Char: search_type(a.ch); break;
        case A_Backspace: case A_Reset: search_backspace(); break;   // X
        case A_Shift: case A_Grab: search_type(" "); break;           // Y
        case A_Paste: search_paste(); break;
        case A_Accept: if (dev == Device::Gamepad) search_key(); else { search_results(); sosk = false; } break;
        case A_Done: case A_Play: case A_Search: search_results(); sosk = false; break;   // Start / View: done
        case A_Back: sosk = false; break;   // B: the keyboard closes, the field keeps the focus (B again clears)
        case A_Left: skc = (skc + cols - 1) % cols; break;
        case A_Right: skc = (skc + 1) % cols; break;
        case A_Up: case A_Down: {
            int r = (skr + (a.a == A_Down ? 1 : 4)) % 5;
            if (r == SOSK_SPECIAL_ROW && skr != SOSK_SPECIAL_ROW) skc = mini::min(3, skc * 4 / 10);
            else if (r != SOSK_SPECIAL_ROW && skr == SOSK_SPECIAL_ROW) skc = mini::min(9, skc * 10 / 4 + 1);
            skr = r;
            break;
        }
        default: break;
        }
    }

    // [UIT 0598] Settings with a controller: two columns. Left / right goes from one to the other, up / down moves inside it, and a
    // setting is picked with A before left / right changes it. LB / RB step through the top bar only. The keyboard and the mouse
    // work as before, and take the focus back to the list.
    bool rail = false;   // the column on the left has the focus
    int pick = -1;       // the setting being changed
    bool pad_on() const { return dev == Device::Gamepad; }
    bool rail_on() const { return rail && pad_on() && set_page(tab) && !sfield && !sosk; }
    bool picking(int i) const { return i >= 0 && pick == i && pad_on(); }
    bool rail_stop(int k) const { return items[k].kind == Item::Heading || (items[k].kind == Item::Group && is_sec(items[k].gid)); }
    int rail_cur() const {   // the part of the page the focus is in (-1: none, as with a search)
        int cur = -1;
        if (!searching()) for (int k = 0; k <= focus[tab] && k < (int)items.size(); k++) if (rail_stop(k)) cur = k;
        return cur;
    }
    void rail_go(int k) {
        focus[tab] = k, follow = true;
        if (k < (int)items.size() && !items[k].focusable()) move_focus(1, false);
    }
    void rail_page(int dir, bool last) {
        int p = 0;
        while (p < 3 && kSetPages[p] != tab) p++;
        switch_tab(kSetPages[(p + dir + 4) % 4]);
        rail = true;
        int to = -1;
        if (!searching()) for (int k = 0; k < (int)items.size(); k++) if (rail_stop(k) && (last || to < 0)) to = k;
        if (to >= 0) rail_go(to);
    }
    void rail_move(int dir, bool wrap) {
        int cur = rail_cur();
        if (!searching()) for (int k = cur + dir; k >= 0 && k < (int)items.size(); k += dir) if (rail_stop(k)) { rail_go(k); return; }
        if (!wrap && tab == kSetPages[dir > 0 ? 3 : 0]) return;   // a held direction stops at the end
        rail_page(dir, dir < 0);
    }
    bool pad_handle(const Action &a) {   // true: done
        Item *it = items.empty() ? nullptr : &items[focus[tab]];
        if (pick >= 0 && !(it && it->kind == Item::Row && it->idx == pick)) pick = -1;
        if (pick >= 0) {
            switch (a.a) {
            case A_Left: case A_Right: step(pick, a.a == A_Left ? -1 : 1, a.repeat, a.fast); return true;
            case A_Up: case A_Down: return true;
            case A_Accept: case A_Back: pick = -1; return true;
            case A_Reset: return false;
            case A_Grab: { int i = pick; pick = -1; if (S[i].type == Type::Int || S[i].type == Type::Float) edit(i); return true; }
            default: pick = -1; break;
            }
        }
        if (a.a == A_TabPrev || a.a == A_TabNext) {
            static const int top[] = {TAB_PLAY, 1, TAB_MODS, TAB_SAVES, TAB_EXTRA, TAB_ABOUT};
            int k = 0;
            while (k < 5 && top[k] != tab && !(k == 1 && set_page(tab))) k++;
            k = (k + (a.a == A_TabNext ? 1 : 5)) % 6;
            switch_tab(k == 1 ? last_set : top[k]);
            rail = k == 1;
            return true;
        }
        if (rail_on()) {
            switch (a.a) {
            case A_Up: rail_move(-1, a.repeat == 0); return true;
            case A_Down: rail_move(1, a.repeat == 0); return true;
            case A_PagePrev: rail_page(-1, false); return true;
            case A_PageNext: rail_page(1, false); return true;
            case A_Accept: rail = false; follow = true; return true;
            case A_Left: case A_Right: if (!a.repeat) rail = false, follow = true; return true;
            case A_Back: switch_tab(TAB_PLAY); return true;
            case A_Play: case A_PlayLog: return false;
            default: return true;
            }
        }
        if ((a.a == A_Left || a.a == A_Right) && it && it->kind != Item::Sv && tab != TAB_PLAY) {
            if (set_page(tab) && !a.repeat) rail = true;
            return true;
        }
        return false;
    }

    void step_tab(int dir) {   // [UIT 0597] in the order shown
        int k = 0;
        while (k < TAB_COUNT - 1 && kTabOrder[k] != tab) k++;
        switch_tab(kTabOrder[(k + dir + TAB_COUNT) % TAB_COUNT]);
    }
    int last_set = 1;   // the settings page "Settings" opens: the one last seen
    void switch_tab(int t) {
        t = (t + TAB_COUNT) % TAB_COUNT;
        if (t == tab) return;
        set_sfield(false);
        rail = false, pick = -1, sv.dock = false;
        tab = t;
        if (set_page(t)) last_set = t;
        if (search_tab(t)) last_stab = t;
        grab = -1;
        if (t == TAB_MODS && task_kind == T_None) mods_reload();   // rebuilds the items
        if (t == TAB_SAVES && sv.page == SP_Slots) sv.scanned = false;   // [UIT 0475] look at the disk again
        if (t == TAB_EXTRA) x_enter();   // [UIT 0587]
        sv.anim_t = -1, svrise = false, xchoose = false;
        build_items();
        clamp_focus();
        frect_valid = false;
    }

    void jump_to(int i) {     // show a setting: its tab, its group opened, focused
        const Setting &s = S[i];
        for (int t = 0; t < TAB_COUNT; t++)
            if (s.tab == kTabKeys[t]) { tab = t; if (set_page(t)) last_set = t; break; }
        if (s.groupFolded) expanded.insert(gid(s));
        if (!s.section.empty()) expanded.insert(sec_gid(s));
        set_sfield(false);
        if (search_tab(tab)) last_stab = tab;
        build_items();
        bool shown = false;
        for (int k = 0; k < (int)items.size(); k++)
            if (items[k].kind == Item::Row && items[k].idx == i) focus[tab] = k, shown = true;
        if (!shown && searching()) {   // [UIT 0251] the tab's search hides it: clear the search
            query[tab].clear();
            build_items();
            for (int k = 0; k < (int)items.size(); k++)
                if (items[k].kind == Item::Row && items[k].idx == i) focus[tab] = k;
        }
        frect_valid = false;
    }

    // ---------------------------------------------------------------- actions
    void flash(const mini::string &t) { toast = t; toast_at = now; }

    void save_now() {
        if (inst.on) { save_at = -1; return; }   // [UIT 0433] the installer has no settings file
        if (save_at < 0) return;
        save_at = -1;
        save_error.clear();
        if (cfg.save(&save_error)) {
            saved_at = now;
            cfg.exists = true;
            SDL_PathInfo info;
            if (SDL_GetPathInfo(cfg.path.c_str(), &info)) cfg_mtime = info.modify_time;
        }
    }

    void reload_if_changed() {   // someone edited ultrainstincttears.cfg (or setup.py ran) while the launcher was open
        SDL_PathInfo info;
        if (save_at >= 0 || !SDL_GetPathInfo(cfg.path.c_str(), &info) || info.modify_time == cfg_mtime) return;
        cfg.load(cfg.path);
        cfg_mtime = info.modify_time;
        flash("ultrainstincttears.cfg changed on disk: reloaded");
    }

    // ---------------------------------------------------------------- [UIT 0036] Install update, Report a problem
    // Both run a Python helper from tools\ (the same Python that builds the game): tools/update.py finds and installs a
    // source package (local zips, and [UIT 0281] the newest GitHub release when the player presses Install update),
    // tools/report.py zips the logs and settings. The launcher shows their progress and results; every dialog works with
    // a controller. The network is only ever used by that helper process, only after the press, never while the game
    // runs (run_helper refuses then, and Play waits for a check or a download): the game is never slowed by an update.
    enum TaskKind { T_None, T_Scan, T_Install, T_Report, T_Mods, T_Guide, T_Build, T_Download, T_Rebuild, T_Setup };   // [UIT 0433] T_Setup: the installer's build   // [UIT 0389] T_Rebuild   // [UIT 0149] T_Guide/T_Build: PGO
    mini::string build_args;   // [UIT 0149] the setup.py options of the running T_Build
    Game task;
    TaskKind task_kind = T_None;
    mini::string task_out, task_prog;
    double task_poll = 0;
    // [UIT 0431] The busy dialog of a helper (update, download, mods, PGO build, report) never looks frozen: a light
    // always moves over the bar and the elapsed clock ticks every second. [UIT 0378] Kept calm and short: one plain
    // stage line ("Preparing the game (2 of 4)", "Almost done" near the end), the bar with its percent, the time so far
    // and one reassuring line. No tools, processes, counts or time-left estimates. Only after kQuietLong s with no
    // output AND no CPU use by the helper's processes: "taking longer than usual" with View details and Report a
    // problem. Nothing is ever stopped from here. The window title and the taskbar button show the percent too.
    // [UIT 0418] Back from 0431, in plain words: the step list on the left, ticked off as it goes (tools/update.py's
    // 'plan' / 'at'; setup.py's steps for the PGO build), the counts inside a step ("1,200 of 4,512 files") and one
    // CPU line ("CPU 87%"). Still no tools, processes, file types or time-left estimates.
    struct Busy {
        double t0 = 0, active_at = 0;
        mini::string title, line, tail, sig, log;
        mini::vector<mini::string> plan;   // [UIT 0418] every step in order
        int at = 0;                         // the current one (1-based; past the end: all done)
        long long done = -1, total = -1;    // the counts inside the step
        mini::string unit;
        bool rollback = false;    // putting the previous version back: never "Almost done"
        int k = 0, n = 0;         // the stage, k of n (tools/update.py's progress fields)
        float shown = 0;          // the bar, eased toward modal.pct
        bool details = false;
        int focus = 0;            // the dialog's buttons (Show details, Open log, Report a problem)
    } busy;
    static constexpr double kQuietLong = 180;
    double cpu = -1, cpu_at = 0;
    TreeCpu tree;                 // the helper's processes: what counts as idle for "taking longer than usual"
    bool awake = false;           // keep_awake is on
    double quit_ask = -100;       // the window's close button while an update runs: the first press asks
    Game side_report;             // a problem report made while a helper still runs (the busy dialog's button)
    int side_state = 0;           // 0 none, 1 running, 2 saved, 3 failed
    mini::string side_out, side_zip;
    mini::string shown_title;     // the window title as last set
    int bar_state = -1;           // the taskbar button's progress state as last set (SDL_ProgressState)
    float bar_val = -1;
    SDL_Mutex *pick_mu = nullptr;
    mini::vector<mini::string> picked;   // from the file dialog (its callback may run on another thread)
    bool picked_ready = false;
    enum PickKind { P_Update, P_Mod, P_InstFolder, P_InstGame, P_InstBase, P_InstUpdate, P_InstKeys } pick_kind = P_Update;   // what the dialog was opened for
    bool scan_file = false;
    struct Pkg { mini::string ref, label, version, commit, when; };
    // [UIT 0281] scan --online's "release" line: the newest GitHub release (tools/update.py online_line)
    struct Rel { mini::string tag, version, asset, when, sha, notes, url, mine, notes_md; long long size = 0; bool newer = false, pre = false, cut = false; };
    bool scan_online = false;
    // [UIT 0320] Advanced > Updates and reports > Check for updates when the launcher starts: once per launcher start,
    // a few seconds in, tools/update.py check in its own background process (not run_helper: no dialog, no busy task,
    // Play and every button stay free). Never while the game runs (Play stops it; it asks again once the game has
    // closed), never after --relaunch, a short time limit, errors only logged. A newer release: a dot on About, one line
    // at the bottom ("Update available: v1.0.x - About > Install update"), never a dialog.
    enum { UC_Off, UC_Armed, UC_Asking, UC_Done } ucheck_state = UC_Off;
    Game ucheck;
    double ucheck_at = 0, ucheck_t0 = 0;
    bool ucheck_said_wait = false, relaunched = false;
    mini::string ucheck_out;
    bool update_avail = false;   // the dot on About and the line at the bottom
    mini::string avail_tag;
    static constexpr double kUcheckDelay = 3.0, kUcheckKill = 20.0;   // seconds after the start; the launcher's own limit
    // [UIT 0389] Settings only a rebuild applies (settings.ini "rebuild = yes": read when setup translates or compiles the
    // game). tools/setup.py records what each finished build was made with (data/built-settings.txt); a setting whose
    // value differs from that record shows one calm line at the bottom and a dot on About, Play asks "Rebuild now" /
    // "Play without them", and About > Rebuild the game runs tools/update.py rebuild (setup on the files already here,
    // backed up and undone on a failure, on the update screen). Set back to the built value: the notice goes. No record
    // (a game built before this): no notice.
    bool built_known = false;
    mini::vector<mini::string> built_k, built_v;
    mini::string rebuild_skip;   // Play without them: the changes it was pressed for (asked again when they differ)
    void load_built() {
        built_k.clear(), built_v.clear();
        mini::string t = read_text(join(join(dir, "data"), "built-settings.txt"));
        built_known = !t.empty();
        for (auto &l : split(t, '\n')) {
            size_t eq = l.find('=');
            if (l.empty() || l[0] == '#' || eq == mini::string::npos) continue;
            built_k.push_back(l.substr(0, eq)), built_v.push_back(l.substr(eq + 1));
        }
    }
    bool rebuild_differs(int i) const {
        if (!built_known || !S[i].rebuild) return false;
        mini::optional<mini::string> b, c = raw(i);
        for (int k = 0; k < (int)built_k.size(); k++)
            if (built_k[k] == S[i].key) { if (!built_v[k].empty() && built_v[k] != "-") b = built_v[k]; break; }
        if (c && (c->empty() || *c == "-")) c = mini::nullopt;
        return token(S[i], read_value(S[i], b)) != token(S[i], read_value(S[i], c));
    }
    mini::vector<int> rebuild_changes() const {
        mini::vector<int> out;
        if (built_known)
            for (int i = 0; i < (int)S.size(); i++)
                if (rebuild_differs(i)) out.push_back(i);
        return out;
    }
    mini::string rebuild_sig() const {
        mini::string s;
        for (int i : rebuild_changes()) s += S[i].key + "=" + tok(i) + ";";
        return s;
    }
    mini::string rebuild_names(const mini::vector<int> &c) const {   // "A", "A and B", "A, B and 2 more"
        mini::string o;
        int n = (int)c.size(), show = n > 3 ? 2 : n;
        for (int k = 0; k < show; k++) o += (k == 0 ? "" : k == show - 1 && n <= 3 ? " and " : ", ") + S[c[k]].name;
        if (n > 3) o += " and " + num(n - 2) + " more";
        return o;
    }
    static constexpr const char *kRebuildLine = "Some changes need the game to be rebuilt. Rebuild now: About > Rebuild the game";
    mini::string rebuild_line() const { return running || rebuild_changes().empty() ? mini::string() : mini::string(kRebuildLine); }

    mini::string setting_text(const char *key) const {
        int i = idx(key);
        auto r = i >= 0 ? raw(i) : cfg.get(key);
        return r && !r->empty() && *r != "-" ? *r : mini::string();
    }
    static mini::string quote(const mini::string &x) { return ut::quote(x); }
    mini::string python_cmd() const {
        mini::string py = setting_text("TOTK_LAUNCHER_PYTHON");
#ifdef _WIN32
        mini::string bundled = join(join(join(dir, "deps"), "python"), "python.exe");   // the package's own (setup.py uses it)
        if (py.empty() && file_exists(bundled)) return quote(bundled);
        return py.empty() ? mini::string("py -3") : py;
#else
        return py.empty() ? mini::string("python3") : py;
#endif
    }
    static mini::string read_text(const mini::string &path) {   // [UIT 0046] shared: never blocks a helper's rename
        return read_shared(path);
    }
    static mini::vector<mini::string> split(const mini::string &t, char c) {
        mini::vector<mini::string> out;
        size_t a = 0;
        for (size_t k = 0; k <= t.size(); k++)
            if (k == t.size() || t[k] == c) {
                mini::string x = t.substr(a, k - a);
                if (!x.empty() && x.back() == '\r') x.pop_back();
                out.push_back(x);
                a = k + 1;
            }
        return out;
    }
    static mini::string json_get(const mini::string &t, const char *key, bool keep_lines = false) {   // one field of update.py's progress file
        mini::string k = mini::string("\"") + key + "\": ";
        size_t p = t.find(k);
        if (p == mini::string::npos) return {};
        p += k.size();
        mini::string v;
        if (p < t.size() && t[p] == '"') {
            for (p++; p < t.size() && t[p] != '"'; p++) {
                if (t[p] == '\\' && p + 1 < t.size()) {
                    char e = t[++p];
                    if (e == 'u') { v += '?'; p += 4; }
                    else v += e == 'n' ? (keep_lines ? '\n' : ' ') : e == 't' ? ' ' : e;
                } else v += t[p];
            }
        } else for (; p < t.size() && t[p] != ',' && t[p] != '}'; p++) v += t[p];
        return v;
    }
    mini::string last_lines(const mini::string &path, int n) const {
        auto ls = split(read_text(path), '\n');
        mini::string out;
        int have = 0;
        for (int k = (int)ls.size() - 1; k >= 0 && have < n; k--)
            if (!ls[k].empty()) { out = ls[k] + (out.empty() ? "" : "\n") + out; have++; }
        return out;
    }

    bool run_helper(TaskKind kind, const char *script, const mini::string &args, const mini::string &title, const mini::string &body) {
        if (task_kind != T_None) { flash("Still busy with the last one"); return false; }
        if (running) { flash("Close the game first"); return false; }
        mini::string tools = join(dir, "tools"), helper = join(tools, script);
        if (!file_exists(helper)) {
            message(title, "This needs the tools folder that comes with the source package, and this game folder does not have it. "
                    "It works in a game folder built from that package with setup.bat.");
            return false;
        }
        save_now();
        mini::string logs = join(dir, "logs");
        SDL_CreateDirectory(logs.c_str());
        task_out = join(logs, mini::string(kind == T_Report ? "report" : kind == T_Scan ? "update-scan" : kind == T_Mods ? "mods-run" :
                                           kind == T_Guide ? "pgo-guide" : kind == T_Build ? "pgo-build" : kind == T_Download ? "update-fetch" : kind == T_Rebuild ? "rebuild-run" : kind == T_Setup ? "setup-run" :
                                           "update-run") + ".txt");
        mini::string err;
        if (!start_process(python_cmd() + " " + quote(helper) + args, dir, task_out, &task, &err)) {
            message("Could not start " + mini::string(script), err);
            return false;
        }
        task_kind = kind;
        modal = Modal();
        modal.kind = Modal::Message;
        modal.title = title, modal.body = body, modal.busy = true, modal.pct = kind == T_Install || kind == T_Mods || kind == T_Download || kind == T_Rebuild || kind == T_Setup ? 0.0f : -1.0f;
        modal.open_t = (float)now;
        busy = Busy();   // [UIT 0431]
        busy.t0 = busy.active_at = now;
        busy.log = task_out;
        return true;
    }

    void update_start(const mini::string &file = {}) {
        if (under_recomplauncher()) { message("Install update", kRlUpdates); return; }   // [UIT 0540]
        mini::string args = " scan --tsv";
        if (!file.empty()) args += " --file " + quote(file);
        scan_file = !file.empty();
        // [UIT 0281] Advanced > Updates and reports > Check GitHub for updates (on unless 0): a picked zip is never checked online
        scan_online = file.empty() && setting_text("TOTK_LAUNCHER_UPDATE_ONLINE") != "0";
        if (scan_online) args += " --online";
        run_helper(T_Scan, "update.py", args, "Looking for an update",
                   !file.empty() ? "Reading " + file : scan_online ? "Asking GitHub for the newest release and looking for UltraInstinctTears-src*.zip packages..."
                                                                   : "Looking for UltraInstinctTears-src*.zip packages...");
    }
    // [UIT 0320] arms the start-up check (startup and the startupcheck script step); delay in seconds
    static constexpr const char *kRlUpdates = "RecompLauncher keeps this up to date. Update the game there.";   // [UIT 0540]
    void startup_check(double delay) {
        if (under_recomplauncher()) { SDL_Log("update check: off (RecompLauncher keeps the game up to date)"); return; }   // [UIT 0540]
        if (relaunched) { SDL_Log("update check: skipped (the launcher restarted itself after an update)"); return; }
        if (setting_text("TOTK_LAUNCHER_UPDATE_ONLINE") == "0") { SDL_Log("update check: off (Check GitHub for updates is off)"); return; }
        if (setting_text("TOTK_LAUNCHER_UPDATE_ON_START") == "0") { SDL_Log("update check: off (Check for updates when the launcher starts is off)"); return; }
        if (!file_exists(join(join(dir, "tools"), "update.py"))) { SDL_Log("update check: skipped (no tools/update.py in the game folder)"); return; }
        ucheck_state = UC_Armed, ucheck_at = now + delay, ucheck_said_wait = false;
    }
    void ucheck_stop(const char *why) {   // Play pressed, or the launcher closes: the check never runs alongside the game
        if (ucheck_state != UC_Asking) return;
        stop_process(&ucheck);
        SDL_Log("update check: stopped (%s)", why);
        note_ucheck(mini::string("stopped: ") + why + ", checks again after the game closes");
        ucheck_state = UC_Armed, ucheck_at = now + kUcheckDelay, ucheck_said_wait = false;   // once more, after the game
    }
    void note_ucheck(const mini::string &line) {   // one line for logs\update-check.txt (players see no launcher log)
        if (SDL_IOStream *f = SDL_IOFromFile(ucheck_out.c_str(), "ab")) {
            mini::string l = "launcher\t" + line + "\n";
            SDL_WriteIO(f, l.c_str(), l.size());
            SDL_CloseIO(f);
        }
    }
    void ucheck_poll() {   // every frame: cheap (a flag, or one non-blocking look at the helper process)
        if (ucheck_state == UC_Armed) {
            if (running) {
                if (!ucheck_said_wait) SDL_Log("update check: waiting until the game has closed"), ucheck_said_wait = true;
                ucheck_at = mini::max(ucheck_at, now + kUcheckDelay);   // a few seconds after it closes, not at once
                return;
            }
            if (now < ucheck_at) return;
            mini::string logs = join(dir, "logs"), err;
            SDL_CreateDirectory(logs.c_str());
            ucheck_out = join(logs, "update-check.txt");
            if (!start_process(python_cmd() + " " + quote(join(join(dir, "tools"), "update.py")) + " check", dir, ucheck_out, &ucheck, &err)) {
                SDL_Log("update check: could not start: %s", err.c_str());
                ucheck_state = UC_Done;
                return;
            }
            ucheck_state = UC_Asking, ucheck_t0 = now;
            return;
        }
        if (ucheck_state != UC_Asking) return;
        if (running) { ucheck_stop("the game started"); return; }
        if (ucheck.running()) {
            if (now - ucheck_t0 > kUcheckKill) {
                stop_process(&ucheck);
                ucheck_state = UC_Done;
                SDL_Log("update check: no answer in %.0f s: given up", kUcheckKill);
                note_ucheck("given up: no answer in 20 s");
            }
            return;
        }
        ucheck_state = UC_Done;
        mini::string error;
        for (auto &l : split(read_text(ucheck_out), '\n')) {
            auto f = split(l, '\t');
            Rel r;
            if (f.size() >= 3 && f[0] == "online") error = tsv_unescape(f[2]);
            if (!parse_rel(f, &r)) continue;
            if (!r.newer) { SDL_Log("update check: up to date (%s is the newest release)", r.tag.c_str()); update_avail = false; return; }
            update_avail = true, avail_tag = r.tag;
            SDL_Log("update check: %s is available (installed: %s)", r.tag.c_str(), r.mine.empty() ? "unknown" : r.mine.c_str());
            flash(avail_line());
            return;
        }
        SDL_Log("update check: could not check: %s", error.empty() ? last_lines(ucheck_out, 3).c_str() : error.c_str());
    }
    mini::string avail_line() const { return "Update available: " + ver_shown(avail_tag) + " - About > Install update"; }
    static bool parse_rel(const mini::vector<mini::string> &f, Rel *rel) {   // update.py online_line's "release" line
        if (f.size() < 12 || f[0] != "release") return false;
        rel->tag = tsv_unescape(f[1]), rel->version = tsv_unescape(f[2]), rel->newer = f[3] == "1", rel->asset = tsv_unescape(f[4]);
        rel->size = atoll(f[5].c_str()), rel->when = tsv_unescape(f[6]), rel->pre = f[7] == "1", rel->sha = f[8];
        rel->notes = tsv_unescape(f[9]), rel->url = tsv_unescape(f[10]), rel->mine = tsv_unescape(f[11]);
        if (f.size() >= 13) rel->notes_md = tsv_unescape(f[12]);   // [UIT 0377] one-line Markdown blocks, and whether they were cut
        rel->cut = f.size() >= 14 && f[13] == "1";
        return true;
    }
    static mini::string tsv_unescape(const mini::string &x) {   // update.py tsv_escape: \\ \n \t
        mini::string o;
        for (size_t k = 0; k < x.size(); k++) {
            if (x[k] == '\\' && k + 1 < x.size()) { char e = x[++k]; o += e == 'n' ? '\n' : e == 't' ? '\t' : e; }
            else o += x[k];
        }
        return o;
    }
    static mini::string mb(long long n) {
        char b[32];
        if (n >= (1 << 20)) snprintf(b, sizeof b, "%.1f MB", n / 1048576.0); else snprintf(b, sizeof b, "%lld KB", (n + 1023) / 1024);
        return b;
    }
    // [UIT 0281] A newer GitHub release: what's new, Install downloads and checks it (update.py download), then the same
    // install as a local zip. "Use a zip instead" is the local path, always there.
    void offer_release(const Rel &r, const mini::vector<Pkg> &pk, const Pkg &cur) {
        confirm("Update available: " + ver_shown(r.tag), "", "Install", false, [this, r] { ask_backup([this, r] { release_download(r.tag); }); });
        bool cut = r.cut;
        modal.notes = release_notes(r.notes_md.empty() ? r.notes : r.notes_md, &cut);
        if (modal.notes.empty()) { ut::NoteBlock b; b.text = "The release has no notes."; modal.notes.push_back(b); }
        if (!r.url.empty()) modal.link = r.url, modal.link_label = cut ? "Full notes on the release page" : "Open the release page";
        modal.after = "Install downloads it from GitHub, checks it (" +
                      (r.sha.empty() ? mini::string("its size; this release publishes no SHA-256") : mini::string("its size and SHA-256")) +
                      ") and installs it like a zip: your saves, settings and game data stay as they are, and the files it replaces are put "
                      "back if the rebuild fails. Please keep the launcher open while it works.";
        modal.cancel = "Later";
        modal.rows.push_back({"Installed now", cur.version.empty() ? (r.mine.empty() ? mini::string("unknown") : ver_shown(r.mine))
                                                                   : ver_shown(cur.version) + " " + cur.commit + "  (" + cur.when + ")"});
        modal.rows.push_back({"New version", ver_shown(r.version) + (r.pre ? "  (pre-release)" : "") + (r.when.empty() ? mini::string() : "  (" + r.when + ")")});
        modal.rows.push_back({"Download", r.asset + ", " + mb(r.size)});
        modal.alt = "Use a zip instead";
        mini::vector<Pkg> keep = pk;
        Pkg c = cur;
        modal.on_alt = [this, keep, c] { if (keep.empty()) pick_zip(); else offer_update(keep, c, false, {}); };
    }
    // [UIT 0377] The notes as blocks for the dialog: Markdown (update.py's one-line blocks, or an older update.py's plain
    // lines, whose "... (the full notes are on the release page)" line becomes the link), every character one the
    // font draws, whole blocks up to the dialog's share.
    static bool font_has(unsigned cp, void *f) { return cp <= 0xFFFF && ((ImFont *)f)->IsGlyphInFont((ImWchar)cp); }
    mini::vector<ut::NoteBlock> release_notes(const mini::string &text, bool *cut) const {
        mini::string t = text;
        for (const char *tail : {"... (the full notes are on the release page)", "Full notes on the release page."}) {
            size_t p = t.rfind(tail);
            if (p != mini::string::npos) { t = t.substr(0, p); *cut = true; }
        }
        mini::vector<ut::NoteBlock> bs = ut::notes_parse(t);
        for (auto &b : bs) b.text = ut::notes_glyph_safe(b.text, font_has, d.reg), b.marker = ut::notes_glyph_safe(b.marker, font_has, d.reg);
        bool c = false;
        bs = ut::notes_excerpt(bs, 1100, 12, &c);
        if (c) *cut = true;
        return bs;
    }
    mini::string modal_text() const {   // the script's bodyhas: the body, the notes, the text under them, the link
        mini::string t = modal.body;
        for (auto &b : modal.notes) t += "\n" + b.marker + (b.marker.empty() ? "" : " ") + b.text;
        if (!modal.link_label.empty()) t += "\n" + modal.link_label;
        if (!modal.after.empty()) t += "\n" + modal.after;
        return t;
    }
    void release_download(const mini::string &tag) {
        task_prog = join(join(dir, "logs"), "update-progress.json");
        SDL_RemovePath(task_prog.c_str());
        run_helper(T_Download, "update.py", " download --tag " + quote(tag) + " --progress " + quote(task_prog),
                   "Downloading " + tag, "Asking GitHub for the release...");
    }

    static void SDLCALL picked_cb(void *ud, const char *const *files, int) {
        App *a = (App *)ud;
        SDL_LockMutex(a->pick_mu);
        a->picked.clear();
        for (int k = 0; files && files[k]; k++) a->picked.push_back(mini::string(files[k]));
        a->picked_ready = true;
        SDL_UnlockMutex(a->pick_mu);
    }
    void pick_zip() {
        static const SDL_DialogFileFilter f[] = {{"Ultra Instinct Tears source package (zip)", "zip"}};
        if (!pick_mu) pick_mu = SDL_CreateMutex();
        pick_kind = P_Update;
        SDL_ShowOpenFileDialog(picked_cb, this, win, f, 1, nullptr, false);
    }

    // online: what the GitHub check found when it offers nothing newer ("" = not checked), shown with the local result
    void offer_update(const mini::vector<Pkg> &pk, const Pkg &cur, bool picked_one, const mini::string &online) {
        if (pk.empty()) {
            modal = Modal();
            modal.kind = Modal::Confirm;
            modal.title = "No update package found";
            modal.body = (online.empty() ? mini::string() : "GitHub: " + online + "\n\n") +
                         "Looked for UltraInstinctTears-src*.zip in the game folder, the folder above it and the folders set in Advanced > "
                         "Updates and reports. Choose a zip yourself, or add the folder where you keep them there.";
            modal.ok = "Choose a zip...", modal.cancel = "Close";
            modal.on_ok = [this] { pick_zip(); };
            modal.open_t = (float)now;
            return;
        }
        const Pkg &p = pk[0];
        bool same = !p.commit.empty() && p.commit == cur.commit;
        mini::string zip = p.ref;
        confirm(same ? "This version is already installed" : "Install this update?",
                mini::string(same ? "Reinstalling puts its files back as they came. " : "") +
                "Your saves, settings and game data stay as they are. The files it replaces are put back "
                "if the rebuild fails. Please keep the launcher open while it works.", same ? "Install anyway" : "Install", false,
                [this, zip, same] { ask_backup([this, zip, same] { update_install(zip, same); }); });
        modal.rows.push_back({"Installed now", cur.version.empty() ? mini::string("unknown") : ver_shown(cur.version) + " " + cur.commit + "  (" + cur.when + ")"});
        modal.rows.push_back({"Package", ver_shown(p.version) + " " + p.commit + "  (" + p.when + ")"});
        modal.rows.push_back({"File", p.label});
        if (!picked_one && pk.size() > 1) modal.rows.push_back({"Other packages found", mini::to_string(pk.size() - 1) + " (older)"});
        if (!online.empty()) modal.rows.push_back({"GitHub", online});
        modal.alt = picked_one ? "Choose another..." : "Choose a zip...";
        modal.on_alt = [this] { pick_zip(); };
    }

    // [UIT 0440] Before each update: back up the whole game first, or not. The answer is for this update only (nothing is
    // saved). Without a backup the update screen has no backup step and tools/update.py still keeps the cheap safeguard
    // (the files it replaces, the settings file, the old game .exe renamed aside), so a failure puts everything back.
    // Update without backup is the default button; Escape asks nothing and starts nothing.
    bool want_backup = false;                       // the answer for the update being started (the download comes first)
    mini::string last_zip;                          // Try again after a failure: the same zip, force and answer
    bool last_force = false, last_backup = false;
    void ask_backup(mini::function<void()> go) {
        confirm("Back up the game first?",
                "A backup lets you go back to your current version, even after the update is installed. It takes longer. "
                "If the update can't be installed, your game is put back either way.",
                "Update without backup", false, [this, go] { want_backup = false; go(); });
        modal.alt = "Back up, then update";
        modal.on_alt = [this, go] { want_backup = true; go(); };
    }
    void update_install(const mini::string &zip, bool force) {
        task_prog = join(join(dir, "logs"), "update-progress.json");
        SDL_RemovePath(task_prog.c_str());
        last_zip = zip, last_force = force, last_backup = want_backup;
        run_helper(T_Install, "update.py", " install " + quote(zip) + " --progress " + quote(task_prog) + (force ? " --force" : "") +
                                           (want_backup ? " --backup" : ""),
                   "Installing the update", "Getting ready...");
    }

    // ---------------------------------------------------------------- [UIT 0389] About > Rebuild the game
    void rebuild_start() {
        auto c = rebuild_changes();
        confirm("Rebuild the game?",
                mini::string(c.empty() ? "Nothing is waiting for a rebuild, but you can rebuild the game anyway. "
                                       : "This puts the changes below into the game. ") +
                "The game is built again from the files already in this folder: nothing is downloaded. Your saves and settings "
                "are kept, and if the rebuild doesn't finish, your game is put back to how it was. Please keep the launcher open "
                "while it works.", "Rebuild", false,
                [this] { rebuild_run(); });
        for (int i : c) modal.rows.push_back({S[i].name, shown(i)});
    }
    void rebuild_run() {
        task_prog = join(join(dir, "logs"), "update-progress.json");
        SDL_RemovePath(task_prog.c_str());
        run_helper(T_Rebuild, "update.py", " rebuild --progress " + quote(task_prog), "Rebuilding the game", "Getting ready...");
    }
    // [UIT 0569] the game was built but not this launcher (it used to say "Update installed" all the same)
    void launcher_failed(const mini::string &lg) {
        modal.title = "The game was updated, the launcher wasn't";
        modal.body = "You can play the new version. This launcher couldn't be rebuilt, so the old one stays and new settings may be missing from it. "
                     "Your settings and saves are kept.\n\nTry About > Rebuild the game. If it happens again, use About > Report a problem.";
        mini::string l = lg.empty() ? task_out : lg;
        modal.alt = "View details";
        modal.on_alt = [l] { open_path(l); };
    }
    void rebuild_done(int code) {
        mini::string t = read_text(task_prog), st = json_get(t, "state"), msg = json_get(t, "msg"), lg = json_get(t, "log");
        load_built();   // what the game is built with now (unchanged after a failure: the record is put back with it)
        if (code == 0 && st == "done") {
            rebuild_skip.clear();
            modal = Modal();
            modal.kind = Modal::Confirm;
            modal.title = "Game rebuilt";
            modal.body = "Your settings and saves are kept.";
            if (json_get(t, "launcher") == "failed") launcher_failed(lg);   // [UIT 0569]
#ifdef _WIN32
            modal.ok = "Play", modal.cancel = "Close";   // the rebuilt launcher (--relaunch) starts the game at once (--play)
            modal.on_ok = [this] {
                mini::string err, l = join(join(dir, "logs"), "launcher-restart.txt");
                si_release();
                if (start_process(quote(join(dir, "UltraInstinctTearsLauncher.exe")) + " --relaunch --play", dir, l, &task, &err)) quit = true;
                else si_claim(dir, true, 0), message("Could not restart the launcher", err);
            };
#else
            modal.ok = "Play", modal.cancel = "Close";
            modal.on_ok = [this] { play(false); };
#endif
            modal.open_t = (float)now;
            return;
        }
        mini::string title = "The game couldn't be rebuilt", body;
        mini::string lead = "The game couldn't be rebuilt. ", stuck = "The game couldn't be rebuilt, and ";
        if (st == "rolled_back") body = "Your game is back to how it was.";
        else if (msg.substr(0, stuck.size()) == stuck) body = msg.substr(stuck.size()), body[0] = (char)SDL_toupper(body[0]);
        else if (msg.substr(0, lead.size()) == lead) body = msg.substr(lead.size());
        else body = "Something went wrong before it finished. View details shows what happened.";
        message(title, body);
        mini::string l = lg.empty() ? task_out : lg;
        modal.alt = "View details";
        modal.on_alt = [l] { open_path(l); };
        modal.cancel = "Report a problem";
        modal.on_cancel = [this] { report_start(); };
    }

    // ---------------------------------------------------------------- [UIT 0149] About > Faster game code (PGO)
    // The three PGO steps of tools/setup.py (--pgo-guide says which is next) as buttons: step 1 builds the profiling
    // exe (--pgo-profile), step 2 is playing, step 3 builds the fast exe from the counts (--pgo); --no-pgo goes back.
    void pgo_start() {
        run_helper(T_Guide, "setup.py", " --pgo-guide --pgo-tsv", "Faster game code (PGO)", "Reading where you are in the steps...");
    }
    void pgo_build(const mini::string &opt) {
        build_args = opt;
        run_helper(T_Build, "setup.py", " " + opt, opt == "--no-pgo" ? "Building the normal version" :
                   opt == "--pgo" ? "Step 3: building the fast version" : opt == "--pgo-shared" ? "Building the fast version" : "Step 1: building the profiling version",
                   "Getting ready...");
    }
    static constexpr bool kReadyMadeRecording = false;   // [UIT 0571] shown once a recording is online (tools/setup.py SHARED_ONLINE)
    void pgo_guide_done(int code) {
        auto ls = split(read_text(task_out), '\n');
        mini::string state, body;
        int raws = 0;
        for (auto &l : ls) {
            auto f = split(l, '\t');
            if (f.size() >= 3 && f[0] == "pgo-state") { state = f[1]; raws = atoi(f[2].c_str()); continue; }
            body += (body.empty() ? "" : "\n") + l;   // [UIT 0466] blank lines kept: they separate the steps from "Now:"
        }
        while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) body.pop_back();
        if (code != 0 || state.empty()) {
            message("Could not read the PGO steps", last_lines(task_out, 6) + "\n\nThe Python command is in Advanced > Updates and reports.");
            return;
        }
        modal = Modal();
        modal.kind = Modal::Confirm;
        modal.title = "Faster game code (PGO)";
        modal.body = body;
        modal.cancel = "Close";
        modal.open_t = (float)now;
        if (state == "normal") {
            modal.ok = "Step 1: build the profiling version";
            modal.on_ok = [this] { pgo_build("--pgo-profile"); };
            if (raws > 0) { modal.alt = "Step 3: build the fast version"; modal.on_alt = [this] { pgo_build("--pgo"); }; }
            else if (kReadyMadeRecording) { modal.alt = "Use the ready-made one"; modal.on_alt = [this] { pgo_build("--pgo-shared"); }; }   // [UIT 0571]
        } else if (state == "profiling") {
            if (raws > 0) { modal.ok = "Step 3: build the fast version"; modal.on_ok = [this] { pgo_build("--pgo"); }; }
            else modal.ok = "OK";
            modal.alt = "Back to the normal build";
            modal.on_alt = [this] { pgo_build("--no-pgo"); };
        } else {   // fast; [UIT 0553] step 1 is offered here too: going back to the normal build first was a whole extra build
            modal.ok = "Step 1: build the profiling version";
            modal.on_ok = [this] { pgo_build("--pgo-profile"); };
            modal.alt = "Back to the normal build";
            modal.on_alt = [this] { pgo_build("--no-pgo"); };
        }
    }
    void pgo_build_done(int code) {
        if (code != 0) {
            message("The build failed", last_lines(task_out, 8) + "\n\nThe game folder keeps the exe it had before when the build stops early. "
                    "Full output: " + task_out);
            mini::string l = task_out;
            modal.alt = "Open log";
            modal.on_alt = [l] { open_path(l); };
            modal.cancel = "Report a problem";   // [UIT 0431]
            modal.on_cancel = [this] { report_start(); };
            return;
        }
        if (build_args == "--pgo-profile")
            message("Profiling version built", "Step 2: press Play and play the way you normally do: explore, have a fight, use "
                    "Ultrahand, visit the sky, a cave and a town. The game runs slower while it counts. Close the game normally, "
                    "then come back to About > Faster game code (PGO) for step 3.");
        else if (build_args == "--pgo")
            message("Fast version built", "The game now uses the PGO build made from your play. Later updates keep using it; after a big "
                    "update you can redo the steps.");
        else if (build_args == "--pgo-shared")
            message("Fast version built", "The game now uses the ready-made recording. Later updates keep using it, and a newer one when there is one.");
        else message("Back on the normal build", "The normal build (no PGO) is installed again.");
    }

    // [UIT 0572] About > Compare benchmarks: the newest report in benchmarks\ against the one before it, so the way to try
    // a setting is: Shift+F8, change it, Shift+F8 again, look here. Share: the newest one as a filled-in "How it runs on my
    // PC" form on GitHub, in the browser; the player reads it there and sends it, or not. Nothing is sent from here.
    mini::vector<mini::string> bench_reports() {   // oldest first (the names are their dates)
        mini::vector<mini::string> n;
        SDL_EnumerateDirectory(join(dir, "benchmarks").c_str(), [](void *ud, const char *, const char *f) {
            mini::string s = f;
            if (s.size() > 4 && s.substr(s.size() - 4) == ".txt") ((mini::vector<mini::string> *)ud)->push_back(s);
            return SDL_ENUM_CONTINUE;
        }, &n);
        for (size_t i = 1; i < n.size(); i++)
            for (size_t k = i; k > 0 && n[k] < n[k - 1]; k--) { mini::string x = n[k]; n[k] = n[k - 1]; n[k - 1] = x; }
        return n;
    }
    void bench_compare() {
        auto names = bench_reports();
        mini::vector<bc::Report> last;   // newest first
        for (int k = (int)names.size() - 1; k >= 0 && last.size() < 2; k--) {
            bc::Report r = bc::parse(read_text(join(join(dir, "benchmarks"), names[k])));
            if (r.ok) last.push_back(r);
        }
        mini::string how = "Stand somewhere busy in the game and press Shift+F8. Then change one setting, go back to the same spot, look the same way and "
                           "press Shift+F8 again. This page then shows what the change did.";
        if (last.empty()) { message("No benchmarks yet", how); return; }
        const bc::Report &b = last[0];
        modal = Modal();
        modal.kind = Modal::Confirm;
        if (last.size() < 2) {
            modal.title = "One benchmark so far";
            modal.body = "One more and they can be compared. " + how;
            modal.rows = {{"Average", bc::num(b.avg, 1) + " FPS"}, {"1% low", bc::num(b.low1, 1) + " FPS"}, {"Slowest frame", bc::num(b.slowest, 1) + " ms"}};
        } else {
            const bc::Report &a = last[1];
            modal.title = "Your last two benchmarks";
            modal.body = bc::verdict(a, b) + "\n\nBefore: " + a.started + ", version " + a.version + "\nAfter: " + b.started + ", version " + b.version;
            if (a.background || b.background) modal.body += "\n\nThe game was in the background for part of a run, so this isn't a fair comparison.";
            else if (a.early || b.early) modal.body += "\n\nOne of the runs was stopped early, so take this as a rough guide.";
            modal.rows.push_back({"Average", bc::change(a.avg, b.avg, "FPS")});
            modal.rows.push_back({"1% low", bc::change(a.low1, b.low1, "FPS")});
            modal.rows.push_back({"Slowest frame", bc::num(a.slowest, 1) + "  \xE2\x86\x92  " + bc::num(b.slowest, 1) + " ms"});
            auto diff = bc::differ(a, b);
            for (auto &c : diff) {
                int i = idx(c.key.c_str());
                auto say = [&](const mini::string &t) { return t == "-" ? mini::string("Default") : i >= 0 ? display_token(S[i], t) : t; };
                modal.rows.push_back({i >= 0 ? S[i].name : c.key, say(c.before) + "  \xE2\x86\x92  " + say(c.after)});
            }
            if (diff.empty()) modal.rows.push_back({"Settings", "the same in both"});
        }
        bc::Report share = b;
        modal.alt = "Share my result";
        modal.on_alt = [this, share] { bench_share(share); };
        modal.ok = "Close";
        modal.open_t = (float)now;
    }
    void bench_share(const bc::Report &b) {
        mini::string cpu = cpu_name(), hw = (cpu.empty() ? mini::string("CPU ?") : cpu) + ", " + (b.gpu.empty() ? mini::string("GPU ?") : b.gpu) +
                           ", " + mini::to_string((SDL_GetSystemRAM() + 512) / 1024) + " GB RAM";
        mini::string url = bc::share_url("https://github.com/SuperSenad/Ultra-Instinct-Tears", b, hw);
        modal = Modal();
        modal.kind = Modal::Confirm;
        modal.title = "Share how it runs on your PC?";
        modal.body = "UIT has only been tested on one PC, so this really helps. Your browser opens a form on GitHub with these details filled in. "
                     "You can read and change everything there, and nothing is sent until you submit it. You need a GitHub account.";
        modal.rows = {{"PC", hw}, {"Average", bc::num(b.avg, 1) + " FPS"}, {"1% low", bc::num(b.low1, 1) + " FPS"}, {"Version", b.version},
                      {"Also in the form", "your UIT settings, no folder names"}};
        modal.ok = "Open the form", modal.cancel = "Cancel";
        modal.on_ok = [this, url] { open_link(url); };
        modal.open_t = (float)now;
    }

    void report_start() {
        run_helper(T_Report, "report.py", "", "Making a problem report", "Collecting the newest logs, your settings and the version...");
    }

    // ---------------------------------------------------------------- [UIT 0431] the busy dialog: what it knows
    static mini::string clock_text(double secs) {   // [UIT 0378] "5:34", "1:05:34"
        long long t = secs < 0 ? 0 : (long long)secs;
        char b[48];
        if (t >= 3600) SDL_snprintf(b, sizeof b, "%lld:%02lld:%02lld", t / 3600, t % 3600 / 60, t % 60);
        else SDL_snprintf(b, sizeof b, "%lld:%02lld", t / 60, t % 60);
        return b;
    }
    static mini::string last_of(const mini::string &text, int n) {   // the last n non-empty lines
        auto ls = split(text, '\n');
        mini::string out;
        int have = 0;
        for (int k = (int)ls.size() - 1; k >= 0 && have < n; k--)
            if (!ls[k].empty()) { out = ls[k] + (out.empty() ? "" : "\n") + out; have++; }
        return out;
    }
    // [UIT 0378] setup.py's step names to the few plain stages (tools/update.py STAGE_OF has the same; this one is for
    // the PGO build, which runs setup.py directly). An unknown step counts as building.
    static int stage_of(const mini::string &name) {
        static const char *k[][2] = {{"check", "1"}, {"romfs", "2"}, {"lift", "2"}, {"compile", "3"}, {"shaders", "3"},
                                     {"textures", "3"}, {"finish", "4"}, {"warm", "4"}};
        for (auto &e : k) if (name == e[0]) return e[1][0] - '0';
        return 3;
    }
    // [UIT 0418] setup.py's step names in plain words for the step list (tools/update.py STEP_TITLES has the same)
    static mini::string step_title(const mini::string &name) {
        static const char *k[][2] = {{"check", "Checking the game files"}, {"romfs", "Packing the game's data"},
                                     {"lift", "Translating the game code"}, {"compile", "Compiling the game"},
                                     {"shaders", "Translating the shaders"}, {"textures", "Preparing the textures"},
                                     {"finish", "Finishing up"}};
        for (auto &e : k) if (name == e[0]) return e[1];
        return "Building the game";
    }
    static mini::string grouped(long long v) {   // 12,345
        mini::string t = num(v < 0 ? -v : v), o;
        for (size_t k = 0; k < t.size(); k++) { if (k && (t.size() - k) % 3 == 0) o += ','; o += t[k]; }
        return (v < 0 ? "-" : "") + o;
    }
    mini::string count_line() const {   // "1,200 of 4,512 files"
        return busy.total > 0 ? grouped(busy.done) + " of " + grouped(busy.total) + (busy.unit.empty() ? "" : " " + busy.unit) : mini::string();
    }
    int cpu_pct() const {   // the whole PC, as Task Manager's CPU column has it; the helper's processes when that is unknown
        if (cpu >= 0) return (int)(cpu + 0.5);
        if (tree.cores >= 0) return (int)(100.0 * tree.cores / mini::max(1, cpu_threads()) + 0.5);
        return -1;
    }
    mini::string cpu_line() const { int c = cpu_pct(); return c < 0 ? mini::string() : "CPU " + num(mini::min(100, c)) + "%"; }
    bool plan_shown() const { return busy.plan.size() >= 2; }
    static mini::string stage_name(int k) {
        static const char *n[] = {"Checking files", "Preparing the game", "Building the game", "Finishing up"};
        return k >= 1 && k <= 4 ? n[k - 1] : "Working";
    }
    void busy_activity(const mini::string &sig) {
        if (sig != busy.sig) busy.sig = sig, busy.active_at = now;
    }
    // tools/update.py's progress file (install, download; mods.py has only step / msg / pct)
    void busy_feed(const mini::string &t) {
        mini::string title = json_get(t, "title"), line = json_get(t, "line"), lg = json_get(t, "log");
        if (!lg.empty()) busy.log = lg;
        busy.title = title;
        busy.rollback = json_get(t, "step") == "rollback";
        busy.k = atoi(json_get(t, "k").c_str()), busy.n = atoi(json_get(t, "n").c_str());
        mini::string plan = json_get(t, "plan"), tot = json_get(t, "total");   // [UIT 0418]
        if (!plan.empty()) busy.plan = split(plan, '|'), busy.at = atoi(json_get(t, "at").c_str());
        busy.total = tot.empty() ? -1 : atoll(tot.c_str()), busy.done = tot.empty() ? -1 : atoll(json_get(t, "done").c_str());
        busy.unit = json_get(t, "unit");
        mini::string tail = json_get(t, "tail", true);
        if (!tail.empty()) busy.tail = tail;
        busy.line = line;
        if (title.empty()) busy_activity(modal.body + "|" + json_get(t, "pct"));   // an older helper: its message is the activity
        else busy_activity(line + "|" + json_get(t, "pct") + "|" + title + "|" + tail.substr(tail.size() > 64 ? tail.size() - 64 : 0));
    }
    // the PGO build: setup.py's own output ("[i/N] name" steps, ninja's "[j/M] command" inside the compile step). The
    // steps and counts only move the bar; the screen shows the stage.
    void build_feed(const mini::string &raw) {
        auto ls = split(raw, '\n');
        if (!ls.empty() && raw.size() >= 16384) ls.erase(ls.begin());   // cut mid-line
        mini::string tail;
        int have = 0;
        for (int k = (int)ls.size() - 1; k >= 0 && have < 12; k--)
            if (!ls[k].empty()) { tail = ls[k] + (tail.empty() ? "" : "\n") + tail; have++; }
        busy.tail = tail;
        busy.line = last_of(tail, 1);
        long long cd = -1, ct = -1;
        int sk = 0, sn = 0;
        for (auto &l : ls) {
            int a = 0, b = 0, pos = 0;
            if (SDL_sscanf(l.c_str(), "[%d/%d] %n", &a, &b, &pos) != 2 || pos <= 0 || b <= 0) continue;
            mini::string rest = l.substr((size_t)pos);
            bool word = !rest.empty();
            for (char ch : rest) if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || (ch >= '0' && ch <= '9'))) word = false;
            if (word) {
                busy.k = stage_of(rest), busy.n = 4, busy.title = stage_name(busy.k);
                sk = a, sn = b, cd = ct = -1;
                if ((int)busy.plan.size() != b) {   // [UIT 0418] setup.py's own steps (the usual seven by name)
                    static const char *order[] = {"check", "romfs", "lift", "compile", "shaders", "textures", "finish"};
                    busy.plan.clear();
                    for (int s2 = 0; s2 < b; s2++) busy.plan.push_back(b == 7 ? step_title(order[s2]) : "Step " + num(s2 + 1));
                }
                if (a >= 1 && a <= b && b != 7) busy.plan[a - 1] = step_title(rest);
                busy.at = a;
            }
            else if (sn) cd = a, ct = b;
        }
        busy.done = ct > 0 ? mini::min(cd, ct) : -1, busy.total = ct > 0 ? ct : -1, busy.unit = "files";
        if (sn > 0) modal.pct = 100.0f * (sk - 1 + (ct > 0 ? (float)mini::min(cd, ct) / ct : 0.0f)) / sn;
        busy_activity(tail.substr(tail.size() > 200 ? tail.size() - 200 : 0));
    }
    void busy_tick() {   // every frame while a helper runs: the CPU every second, the bar eased
        if (now - cpu_at >= 1.0) { cpu_at = now, cpu = cpu_busy(); tree = long_task() ? tree_cpu(&task) : TreeCpu(); }
        float to = modal.pct < 0 ? 0 : modal.pct;
        busy.shown = snap ? to : busy.shown + (to - busy.shown) * mini::min(1.0f, (float)dt * 5.0f);
        if (busy.shown > to) busy.shown = to;
    }
    double quiet() const { return now - busy.active_at; }
    bool long_task() const { return task_kind == T_Install || task_kind == T_Download || task_kind == T_Mods || task_kind == T_Build || task_kind == T_Rebuild || task_kind == T_Setup || inst_native_busy(); }
    // truly idle: the helper's processes use no CPU (under 5 % of one thread; the whole PC under 3 % when they cannot be
    // read). Unknown: never said
    bool idle() const { return tree.cores >= 0 ? tree.cores < 0.05 : cpu >= 0 && cpu < 3; }
    // no new output for minutes and nothing using the CPU: maybe stuck (never said while something works)
    bool taking_long() const { return quiet() >= kQuietLong && idle(); }
    // [UIT 0378] the busy dialog's one status line: the stage in plain words ("Preparing the game (2 of 4)"), "Almost
    // done" near the end, or the helper's own message when it names no stage (mods, reports)
    bool almost_done() const { return !busy.rollback && !busy.title.empty() && (modal.pct >= 95 || (busy.k > 0 && busy.k == busy.n)); }
    mini::string busy_status() const {
        if (busy.title.empty()) return modal.body;
        if (almost_done()) return "Almost done";
        return busy.title + (busy.k > 0 && busy.n > 0 ? " (" + num(busy.k) + " of " + num(busy.n) + ")" : mini::string());
    }
    mini::string busy_text() {   // what the busy dialog shows, for the tests (busyhas / busynot)
        mini::string o = modal.title + " | " + busy_status() + " | Elapsed " + clock_text(now - busy.t0);
        if (modal.pct >= 0) o += " | " + num((long long)modal.pct) + "%";
        if (plan_shown())   // [UIT 0418] the step list: done ones ticked, the current one marked
            for (int k = 0; k < (int)busy.plan.size(); k++) o += mini::string(" | ") + (k + 1 < busy.at ? "[x] " : k + 1 == busy.at ? "[>] " : "[ ] ") + busy.plan[k];
        if (!count_line().empty()) o += " | " + count_line();
        if (long_task() && !cpu_line().empty()) o += " | " + cpu_line();
        if (long_task()) o += " | You can keep using your PC. Please keep this window open.";
        for (auto &b : busy_buttons()) o += " | " + b.label;
        return o;
    }
    void request_quit() {   // [UIT 0431] the window's close button
        if (inst.on) { inst_request_quit(); return; }   // [UIT 0433]
        if (task_kind != T_None && long_task() && modal.busy && now - quit_ask > 6 && cmds.empty()) {
            quit_ask = now;
            flash(task_kind == T_Install ? "The update is still installing. Close again to close the launcher anyway"
                  : task_kind == T_Rebuild ? "The game is still being rebuilt. Close again to close the launcher anyway"
                                         : "Still working. Close again to close the launcher anyway");
            return;
        }
        if (cmds.empty() && modal.kind == Modal::None && sv_ask_quit()) return;   // [UIT 0581] closed again while it asks: closes
        quit = true;
    }
    // the window title and the taskbar button (SDL 3.4: the Windows taskbar progress) follow the busy dialog
    void progress_chrome() {
        bool on = (task_kind != T_None || inst_native_busy()) && modal.busy;   // [UIT 0433] the installer's own work too
        bool stay = on && long_task();
        if (stay != awake) { keep_awake(stay); awake = stay; }   // [UIT 0431] no sleep in the middle of an update
        mini::string t = inst.on ? "Ultra Instinct Tears Setup" : "Ultra Instinct Tears Launcher";
        if (on) t = (modal.pct >= 0 ? num((long long)modal.pct) + "% - " : mini::string()) + modal.title + " - " + t;
        if (t != shown_title) { SDL_SetWindowTitle(win, t.c_str()); shown_title = t; }
        int st = bar_state;
        if (on) st = modal.pct > 0 ? SDL_PROGRESS_STATE_NORMAL : SDL_PROGRESS_STATE_INDETERMINATE;
        else if (bar_state == SDL_PROGRESS_STATE_ERROR) st = modal.kind == Modal::None ? SDL_PROGRESS_STATE_NONE : bar_state;   // red until the message is closed
        else st = SDL_PROGRESS_STATE_NONE;
        if (st != bar_state) { SDL_SetWindowProgressState(win, (SDL_ProgressState)st); bar_state = st; }
        float v = on && modal.pct > 0 ? modal.pct / 100.0f : 0.0f;
        if (st == SDL_PROGRESS_STATE_NORMAL && mini::fabs(v - bar_val) >= 0.005f) { SDL_SetWindowProgressValue(win, v); bar_val = v; }
    }
    void busy_done_chrome(int code) {   // the helper has ended: the taskbar turns red on a failure, the window asks for attention
        bool prog = task_kind == T_Install || task_kind == T_Download || task_kind == T_Mods || task_kind == T_Rebuild || task_kind == T_Setup;   // the others write no progress file
        mini::string st = prog && !task_prog.empty() ? json_get(read_text(task_prog), "state") : mini::string();
        bool failed = code != 0 || st == "failed" || st == "rolled_back";
        if (failed && long_task()) { SDL_SetWindowProgressState(win, SDL_PROGRESS_STATE_ERROR); bar_state = SDL_PROGRESS_STATE_ERROR; }
        if (long_task() && !(SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS)) { SDL_FlashWindow(win, SDL_FLASH_UNTIL_FOCUSED); notify_sound(!failed); }
        if (awake) { keep_awake(false); awake = false; }
    }
    // a problem report while the helper still runs (it may be stuck): report.py in its own process, the busy dialog stays
    void side_report_start() {
        if (side_state == 1) return;
        if (inst.on) { inst_report_now(); return; }   // [UIT 0448] the installer's own report (its logs, no Python needed)
        mini::string helper = join(join(dir, "tools"), "report.py"), err;
        if (!file_exists(helper)) { flash("Making a report needs the tools folder from the source package"); return; }
        side_out = join(join(dir, "logs"), "report-during-task.txt");
        if (!start_process(python_cmd() + " " + quote(helper), dir, side_out, &side_report, &err)) { flash("Could not start the report: " + err); return; }
        side_state = 1, side_zip.clear();
    }
    void side_poll() {
        if (side_state != 1 || side_report.running()) return;
        mini::string zip = last_lines(side_out, 1);
        if (side_report.exit_code == 0 && zip.find(".zip") != mini::string::npos) side_state = 2, side_zip = zip, flash("Problem report saved: " + zip);
        else side_state = 3, flash("Could not make the report: see logs\\report-during-task.txt");
    }
    struct BusyButton { mini::string label; mini::function<void()> fn; };
    mini::vector<BusyButton> busy_buttons() {   // [UIT 0378] Show details only; after a real stall View details and Report a problem
        mini::vector<BusyButton> b;
        if (!long_task()) return b;
        bool stalled = taking_long() || side_state != 0;
        b.push_back({busy.details ? "Hide details" : stalled ? "View details" : "Show details", [this] { busy.details = !busy.details; }});
        if (busy.details) {
            mini::string l = busy.log;
            b.push_back({"Open log", [l] { open_path(l); }});
        }
        if (side_state == 2) {
            mini::string z = side_zip;
            size_t sl = z.rfind('\\'), sl2 = z.rfind('/');
            size_t cut = sl == mini::string::npos ? sl2 : sl2 == mini::string::npos ? sl : mini::max(sl, sl2);
            mini::string folder = cut == mini::string::npos ? dir : z.substr(0, cut);
            b.push_back({"Show the report", [folder] { open_path(folder); }});
        } else if (stalled)
            b.push_back({side_state == 1 ? "Making a report..." : "Report a problem", [this] { side_report_start(); }});
        if (inst.on && inst.fresh && !inst.repair && !inst.cancelling) b.push_back({"Cancel", [this] { inst_ask_cancel(); }});   // [UIT 0433]
        return b;
    }
    void busy_action(const Action &a) {
        auto b = busy_buttons();
        if (b.empty()) return;
        int n = (int)b.size();
        busy.focus = mini::min(busy.focus, n - 1);
        switch (a.a) {
        case A_Left: case A_Up: busy.focus = mini::max(0, busy.focus - 1); break;
        case A_Right: case A_Down: busy.focus = mini::min(n - 1, busy.focus + 1); break;
        case A_Accept: b[busy.focus].fn(); break;
        case A_Back: if (inst.on) inst_ask_cancel(); else flash("This closes by itself when it's done"); break;   // [UIT 0433]
        default: break;
        }
    }

    void poll_task() {
        if (pick_mu) {
            SDL_LockMutex(pick_mu);
            bool ready = picked_ready;
            mini::vector<mini::string> f = picked;
            picked_ready = false;
            SDL_UnlockMutex(pick_mu);
            if (ready && !f.empty()) {
                if (pick_kind == P_Mod) mods_install(f, "install");
                else if (pick_kind >= P_InstFolder) inst_picked(pick_kind, f[0]);   // [UIT 0433]
                else update_start(f[0]);
            }
        }
        side_poll();   // [UIT 0431]
        if (task_kind == T_None) { progress_chrome(); return; }
        if (task_kind == T_Build && modal.busy && (now - task_poll > 0.5 || snap)) {   // [UIT 0149] setup.py's newest line
            task_poll = now;
            build_feed(read_tail(task_out, 16384));   // [UIT 0431] its step, counts and the last lines
        }
        if ((task_kind == T_Install || task_kind == T_Mods || task_kind == T_Download || task_kind == T_Rebuild || task_kind == T_Setup) && (now - task_poll > 0.25 || snap)) {
            task_poll = now;
            mini::string t = read_text(task_prog);
            if (!t.empty() && modal.busy) {
                mini::string step = json_get(t, "step"), msg = json_get(t, "msg");
                modal.pct = (float)atoi(json_get(t, "pct").c_str());
                modal.body = msg.empty() || msg[0] == '[' ? step : msg;
                busy_feed(t);   // [UIT 0431]
            }
        }
        busy_tick();
        progress_chrome();
        if (task.running()) return;
        busy_done_chrome(task.exit_code);
        TaskKind k = task_kind;
        task_kind = T_None;
        int code = task.exit_code;
        close_modal(true);
        if (inst.on && (k == T_Setup || k == T_Install)) { inst_task_done(k, code); return; }   // [UIT 0433] the installer
        if (k == T_Mods) { mods_done(code); return; }
        if (k == T_Guide) { pgo_guide_done(code); return; }
        if (k == T_Build) { pgo_build_done(code); return; }
        if (k == T_Scan) {
            auto ls = split(read_text(task_out), '\n');
            mini::vector<Pkg> pk;
            Pkg cur;
            mini::string error, online;
            Rel rel;
            bool have_rel = false;
            for (auto &l : ls) {
                auto f = split(l, '\t');
                if (f.size() >= 2 && f[0] == "error") error = f[1];
                if (f.size() >= 3 && f[0] == "online" && f[1] == "error") online = "could not check: " + tsv_unescape(f[2]);
                if (parse_rel(f, &rel)) {   // [UIT 0281]
                    have_rel = true;
                    update_avail = rel.newer, avail_tag = rel.tag;   // [UIT 0320] the notice follows the newest answer
                    if (!rel.newer) online = "up to date (" + rel.tag + " is the newest release)";
                    continue;
                }
                if (f.size() < 6) continue;
                Pkg p{f[1], f[2], f[3], f[4], f[5]};
                if (f[0] == "current") cur = p;
                else if (f[0] == "package") pk.push_back(p);
            }
            if (code != 0 || (!error.empty() && pk.empty())) {
                message("Could not read the update package", error.empty() ? last_lines(task_out, 6) : error);
                return;
            }
            if (scan_online && online.empty() && !have_rel) online = "could not check";
            if (have_rel && rel.newer) offer_release(rel, pk, cur);
            else offer_update(pk, cur, scan_file, online);
        } else if (k == T_Download) {   // [UIT 0281] downloaded and checked: the same install as a local zip
            mini::string t = read_text(task_prog), st = json_get(t, "state"), msg = json_get(t, "msg"), zip = json_get(t, "zip");
            if (code == 0 && st == "done" && !zip.empty() && file_exists(zip)) { update_install(zip, false); return; }
            // [UIT 0378] plain words; the reason when the updater gives one, the log behind View details
            mini::string lead = "The update couldn't be downloaded. ", lg = json_get(t, "log");
            mini::string body = msg.substr(0, lead.size()) == lead ? msg.substr(lead.size())
                              : "Nothing in your game was changed." + (msg.empty() ? mini::string() : " " + msg);
            message("The update couldn't be downloaded", body + "\n\nYou can try again later, or choose an update zip yourself.");
            modal.alt = "Choose a zip...";
            modal.on_alt = [this] { pick_zip(); };
            mini::string l = lg.empty() ? task_out : lg;
            modal.cancel = "View details";
            modal.on_cancel = [l] { open_path(l); };
        } else if (k == T_Rebuild) {
            rebuild_done(code);
        } else if (k == T_Install) {
            mini::string t = read_text(task_prog), st = json_get(t, "state"), msg = json_get(t, "msg"), lg = json_get(t, "log");
            if (code == 0 && st == "done") {
                update_avail = false;   // [UIT 0320]
                modal = Modal();
                modal.kind = Modal::Confirm;
                modal.title = "Update installed";
                modal.body = "Your settings and saves are kept.";   // [UIT 0378]
                if (json_get(t, "launcher") == "failed") launcher_failed(lg);   // [UIT 0569]
#ifdef _WIN32
                // [UIT 0378] Play: the new launcher (--relaunch) starts the game at once (--play)
                modal.ok = "Play", modal.cancel = "Close";
                modal.on_ok = [this] {
                    mini::string err, l = join(join(dir, "logs"), "launcher-restart.txt");
                    si_release();   // [UIT 0272] the new copy takes the folder's mutex (--relaunch: it waits for it)
                    if (start_process(quote(join(dir, "UltraInstinctTearsLauncher.exe")) + " --relaunch --play", dir, l, &task, &err)) quit = true;
                    else si_claim(dir, true, 0), message("Could not restart the launcher", err);
                };
#else
                modal.ok = "OK";
#endif
                modal.open_t = (float)now;
            } else {
                // [UIT 0378] in plain words only; what happened is behind View details (the update's log)
                mini::string title = "The update couldn't be installed", body;
                mini::string stuck = "The update couldn't be installed, and ", nostart = "The update couldn't be started. ";
                if (st == "rolled_back") body = "Your game is back to how it was.";
                else if (msg.substr(0, stuck.size()) == stuck) body = msg.substr(stuck.size()), body[0] = (char)SDL_toupper(body[0]);
                else if (msg.substr(0, nostart.size()) == nostart) title = "The update couldn't be started", body = msg.substr(nostart.size());
                else body = "Something went wrong before it finished. View details shows what happened.";
                message(title, body);
                mini::string l = lg.empty() ? task_out : lg;
                modal.alt = "View details";
                modal.on_alt = [l] { open_path(l); };
                if (!last_zip.empty() && file_exists(last_zip)) {   // [UIT 0440] the same update again, as it was asked for
                    modal.ok = "Try again", modal.cancel = "Close";   // (a problem report: About > Report a problem)
                    modal.on_ok = [this] { want_backup = last_backup; update_install(last_zip, last_force); };
                } else {
                    modal.cancel = "Report a problem";
                    modal.on_cancel = [this] { report_start(); };
                }
            }
        } else if (k == T_Report) {
            mini::string zip = last_lines(task_out, 1);
            if (code != 0 || zip.find(".zip") == mini::string::npos) {
                message("Could not make the report", last_lines(task_out, 6) + "\n\nThe Python command is in Advanced > Updates and reports.");
                return;
            }
            mini::string notes = last_lines(task_out, 3);
            size_t zp = notes.find(zip);
            if (zp != mini::string::npos) notes = notes.substr(0, zp);
            message("Problem report saved", zip + "\n\n" + notes.substr(0, 400) +
                    "\n\nAttach this zip to your bug report. It holds logs and settings only: no game files or saves. "
                    "Your settings file shows your folder paths.");
            size_t sl = zip.rfind('\\'), sl2 = zip.rfind('/');
            size_t cut = sl == mini::string::npos ? sl2 : sl2 == mini::string::npos ? sl : mini::max(sl, sl2);
            mini::string folder = cut == mini::string::npos ? dir : zip.substr(0, cut);
            modal.alt = "Show in folder";
            modal.on_alt = [folder] { open_path(folder); };
        }
    }

    // ---------------------------------------------------------------- [UIT 0059] Mods tab
    // The list is src/host/modfs.c itself (built into the launcher), so it shows exactly the order, the on/off states
    // and the winner of each file the game will use. Order and on/off go to <mods>/load-order.txt; installing and
    // uninstalling run tools/mods.py (zip / 7z / rar / folder, layout detection, broken archives) like Install update.
    // Nothing here runs while the game runs, and nothing is read by the game when there are no mods.
    Modfs mods{};
    mini::string mods_loaded;            // the folder mods was read from
    SDL_Time mods_mtime = 0;
    double mods_check = 0;
    mini::vector<mini::string> inbox;    // waiting in mods-inbox
    int grab = -1;                       // the mod being moved (pad: Y, then up / down; A, B or Y drops it)
    mini::string mods_focus;             // focus this mod (folder name) after the next list rebuild
    mini::string mods_op;                // what the running T_Mods task does: install, inbox, remove, undo
    mini::vector<mini::string> mods_placed;   // per mod (same index): game paths it was placed at by file name (uit-placed.txt)

    // "UI/LayoutArchive/x.zs" -> "UI > LayoutArchive" (where) and "x.zs" (the file)
    static mini::string place_dir(const mini::string &g) {
        size_t sl = g.rfind('/');
        if (sl == mini::string::npos) return "the top of the game's files";
        mini::string o;
        for (char ch : g.substr(0, sl)) { if (ch == '/') o += " > "; else o += ch; }
        return o;
    }
    static mini::string place_file(const mini::string &g) {
        size_t sl = g.rfind('/');
        return sl == mini::string::npos ? g : g.substr(sl + 1);
    }
    // plain words for files placed by name: "Placed in UI > LayoutArchive, replacing the game's Common...blarc.zs."
    static mini::string placed_text(const mini::vector<mini::string> &ps, size_t show = 4) {
        if (ps.size() == 1) return "Placed in " + place_dir(ps[0]) + ", replacing the game's " + place_file(ps[0]) + ".";
        mini::string t = "Placed " + num((long long)ps.size()) + " files, each replacing the game's file of that name:";
        for (size_t i = 0; i < ps.size() && i < show; i++) t += "\n\xE2\x80\xA2 " + place_file(ps[i]) + " in " + place_dir(ps[i]);
        if (ps.size() > show) t += "\n\xE2\x80\xA2 and " + num((long long)(ps.size() - show)) + " more";
        return t;
    }
    mini::vector<mini::string> dropped;  // files dropped on the window (SDL_EVENT_DROP_FILE)
    bool drop_open = false;
    struct Canon {               // the game's RomFS files a mod also ships, cached across reloads (a hash set: big mods
        mini::string root, buf;  // have tens of thousands of files, and moving a mod reloads the list)
        mini::vector<mini::string> keys;
        mini::vector<signed char> vals;   // 0 empty, 1 the game has it, -1 it does not
        size_t used = 0;
        static uint64_t hash(const char *p) { uint64_t h = 1469598103934665603ull; for (; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ull; return h; }
        signed char *slot(const char *p) {
            if ((used + 1) * 2 > keys.size()) {
                mini::vector<mini::string> ok = mini::move(keys);
                mini::vector<signed char> ov = mini::move(vals);
                size_t n = ok.size() ? ok.size() * 2 : 1024;
                keys = mini::vector<mini::string>(), vals = mini::vector<signed char>();
                keys.resize(n), vals.resize(n);
                for (size_t k = 0; k < n; k++) vals[k] = 0;
                used = 0;
                for (size_t k = 0; k < ok.size(); k++) if (ov[k]) *slot(ok[k].c_str()) = ov[k], keys[last] = mini::move(ok[k]);
            }
            size_t m = keys.size() - 1, i = (size_t)hash(p) & m;
            while (vals[i] && keys[i] != p) i = (i + 1) & m;
            if (!vals[i]) keys[i] = p, used++;
            last = i;
            return &vals[i];
        }
        size_t last = 0;
        bool indexed = false;    // root holds setup.py's romfs.bin + runtime-index.bin: every game path, lower case, is in the set
        void clear() { keys = mini::vector<mini::string>(), vals = mini::vector<signed char>(), used = 0, indexed = false; }
        static mini::string lower(const char *p) { mini::string l; for (; *p; p++) l += (char)SDL_tolower((unsigned char)*p); return l; }
        bool load_index(const mini::string &file) {   // "TOTKRFS1", u64 count, u64 strings; {u64 off, u64 size, u32 name, u32 len}
            size_t n = 0;
            unsigned char *b = (unsigned char *)SDL_LoadFile(file.c_str(), &n);
            if (!b) return false;
            auto u64 = [&](size_t o) { uint64_t v = 0; for (int k = 7; k >= 0; k--) v = v << 8 | b[o + k]; return v; };
            auto u32 = [&](size_t o) { uint32_t v = 0; for (int k = 3; k >= 0; k--) v = v << 8 | b[o + k]; return v; };
            bool ok = n >= 24 && !SDL_memcmp(b, "TOTKRFS1", 8);
            uint64_t cnt = ok ? u64(8) : 0, so = ok ? u64(16) : 0;
            if (ok && (cnt > (n - 24) / 24 || so > n)) ok = false;
            for (uint64_t i = 0; ok && i < cnt; i++) {
                size_t e = 24 + (size_t)i * 24;
                uint64_t no = so + u32(e + 16), nl = u32(e + 20);
                if (nl == 0 || no + nl > n) { ok = false; break; }
                mini::string l = lower(mini::string((const char *)b + no, (size_t)nl - 1).c_str());
                *slot(l.c_str()) = 1;
            }
            SDL_free(b);
            if (!ok) clear();
            return indexed = ok;
        }
    };
    Canon canon;                         // RomFS lookups for "files the game does not have" (cached across reloads)

    mini::string abs_path(const mini::string &p) const {
        bool abs = !p.empty() && (p[0] == '/' || p[0] == '\\' || (p.size() > 1 && p[1] == ':'));
        return abs ? p : join(dir, p);
    }
    mini::string mods_dir() const {
        mini::string m = setting_text("TOTK_MODS_DIR");
        return abs_path(m.empty() ? mini::string("mods") : m);
    }
    static mini::string trim_slash(mini::string p) { return ut::trim_slash(p); }
    static mini::string parent_of(const mini::string &p) {
        size_t a = p.rfind('/'), b = p.rfind('\\'), n = mini::string::npos;
        size_t cut = a == n ? b : b == n ? a : mini::max(a, b);
        return cut == n ? mini::string() : p.substr(0, cut);
    }
    static mini::string base_of(const mini::string &p) {
        mini::string q = trim_slash(p), up = parent_of(q);
        return up.empty() ? q : q.substr(up.size() + 1);
    }
    mini::string inbox_dir() const {   // next to the mods folder (tools/mods.py: md.parent / mods-inbox)
        mini::string up = parent_of(trim_slash(mods_dir()));
        return join(up.empty() ? dir : up, "mods-inbox");
    }
    bool mods_on() const { return setting_text("TOTK_MODS") != "0"; }
    static mini::string fmt_bytes(uint64_t b) {
        char t[32];
        if (b >= 1000ull * 1000 * 1000) SDL_snprintf(t, sizeof t, "%.1f GB", b / 1e9);
        else if (b >= 1000ull * 1000) SDL_snprintf(t, sizeof t, "%.1f MB", b / 1e6);
        else if (b >= 1000) SDL_snprintf(t, sizeof t, "%.0f KB", b / 1e3);
        else SDL_snprintf(t, sizeof t, "%u bytes", (unsigned)b);
        return t;
    }
    static mini::string num(long long v) { char t[32]; SDL_snprintf(t, sizeof t, "%lld", v); return t; }
    static mini::string plural(long long v, const char *one, const char *many) { return num(v) + " " + (v == 1 ? one : many); }
    mini::string mod_title(int k) const {
        const ModfsMod &m = mods.mods[k];
        return m.title[0] ? mini::string(m.title) : mini::string(m.name);
    }

    static const char *canon_cb(const char *path, void *ud) {   // the game has this RomFS file (any case on Windows)
        Canon *c = (Canon *)ud;
        if (c->indexed) {
            c->buf = Canon::lower(path);
            signed char *v = c->slot(c->buf.c_str());
            if (!*v) *v = -1;
            return *v > 0 ? path : nullptr;
        }
        signed char *v = c->slot(path);
        if (!*v) {
            c->buf = join(c->root, path);
            SDL_PathInfo pi;
            *v = SDL_GetPathInfo(c->buf.c_str(), &pi) && pi.type == SDL_PATHTYPE_FILE ? 1 : -1;
        }
        return *v > 0 ? path : nullptr;
    }
    static SDL_Time mtime(const mini::string &p) {
        SDL_PathInfo pi;
        return SDL_GetPathInfo(p.c_str(), &pi) ? pi.modify_time : 0;
    }
    void inbox_scan() {
        inbox.clear();
        mini::string ib = inbox_dir();
        mini::vector<mini::string> names;   // the top level only (SDL_GlobDirectory would walk every file of a mod folder)
        SDL_EnumerateDirectory(ib.c_str(), [](void *ud, const char *, const char *f) {
            ((mini::vector<mini::string> *)ud)->push_back(f);
            return SDL_ENUM_CONTINUE;
        }, &names);
        for (auto &nm : names) {
            mini::string low;
            for (char ch : nm) low += (char)SDL_tolower((unsigned char)ch);
            if (low == "installed" || low == "failed" || low == "readme.txt" || low.empty() || low[0] == '.') continue;
            SDL_PathInfo pi;
            bool folder = SDL_GetPathInfo(join(ib, nm).c_str(), &pi) && pi.type == SDL_PATHTYPE_DIRECTORY;
            auto ends = [&](const char *e) { size_t l = SDL_strlen(e); return low.size() > l && low.compare(low.size() - l, l, e) == 0; };
            if (folder || ends(".zip") || ends(".7z") || ends(".rar") || ends(".tar") || ends(".tgz") || ends(".tar.gz") ||
                ends(".zs") || ends(".ips") || ends(".pchtxt"))   // a bare game file (placed by name); code patches: built in at the rebuild
                inbox.push_back(nm);
        }
        for (size_t a = 1; a < inbox.size(); a++)
            for (size_t b = a; b > 0 && inbox[b] < inbox[b - 1]; b--) mini::swap(inbox[b], inbox[b - 1]);
    }
    void mods_reload() {
        mini::string keep = mods_focus;
        if (keep.empty() && tab == TAB_MODS && focus[tab] < (int)items.size() && items[focus[tab]].kind == Item::Mod)
            keep = mods.mods[items[focus[tab]].idx].name;
        mini::string g = grab >= 0 && grab < mods.nmods ? mini::string(mods.mods[grab].name) : mini::string();
        modfs_free(&mods);
        mini::string md = mods_dir(), rp = romfs_path();
        SDL_PathInfo pi;
        bool have = !rp.empty() && SDL_GetPathInfo(rp.c_str(), &pi) && pi.type == SDL_PATHTYPE_DIRECTORY;
        if (canon.root != rp) {
            canon.clear(), canon.root = rp;
            mini::string idx = join(rp, "runtime-index.bin");
            if (have && SDL_GetPathInfo(idx.c_str(), &pi) && pi.type == SDL_PATHTYPE_FILE) canon.load_index(idx);
        }
        modfs_load(&mods, md.c_str(), 1, have ? canon_cb : nullptr, nullptr, &canon);
        mods_placed.clear();
        for (int k = 0; k < mods.nmods; k++) {
            mini::string t;
            if (SDL_GetPathInfo(join(join(md, mods.mods[k].name), "uit-placed.txt").c_str(), &pi)) t = read_text(join(join(md, mods.mods[k].name), "uit-placed.txt"));
            mods_placed.push_back(t);
        }
        mods_loaded = md;
        mods_mtime = mtime(md);
        mods_check = now;
        inbox_scan();
        grab = -1;
        for (int k = 0; k < mods.nmods; k++) if (!g.empty() && g == mods.mods[k].name) grab = k;
        if (tab == TAB_MODS) {
            build_items();
            if (!keep.empty())
                for (int i = 0; i < (int)items.size(); i++)
                    if (items[i].kind == Item::Mod && keep == mods.mods[items[i].idx].name) { focus[tab] = i; follow = true; }
            clamp_focus();
        }
        mods_focus.clear();
    }
    bool mods_dirty = false;
    void mods_poll() {
        if (mods_dirty && task_kind == T_None) {   // Load mods or the folder changed: list again, focus stays on that setting
            mods_dirty = false;
            const Item *it = focus[tab] < (int)items.size() ? &items[focus[tab]] : nullptr;
            int row = it && it->kind == Item::Row ? it->idx : -1;
            mods_reload();
            if (row >= 0 && tab == TAB_MODS)
                for (int k = 0; k < (int)items.size(); k++)
                    if (items[k].kind == Item::Row && items[k].idx == row) focus[tab] = k;
        }   // Explorer added or removed a mod, the folder setting changed, or a download landed in the inbox
        if (running || task_kind != T_None || (tab != TAB_MODS && tab != TAB_PLAY) || now - mods_check < 1.5) return;
        mods_check = now;
        mini::string md = mods_dir();
        size_t nin = inbox.size();
        if (md != mods_loaded || mtime(md) != mods_mtime) { mods_reload(); return; }
        inbox_scan();
        if (inbox.size() != nin && tab == TAB_MODS) build_items(), clamp_focus();
    }
    bool mods_write(const mini::vector<int> &order, const mini::vector<int> &on) {   // order[0] = highest
        mini::vector<const char *> names;
        mini::vector<int> en;
        for (size_t k = 0; k < order.size(); k++) names.push_back(mods.mods[order[k]].name), en.push_back(on[k]);
        if (modfs_write_order(mods_loaded.c_str(), names.data(), en.data(), (int)names.size()) != 0) {
            message("Could not save the load order", "load-order.txt could not be written in\n" + mods_loaded +
                    "\n\nIs the folder read-only, or is the file open in another program?");
            return false;
        }
        mods_reload();
        return true;
    }
    mini::vector<int> mods_ids() const { mini::vector<int> v; for (int k = 0; k < mods.nmods; k++) v.push_back(k); return v; }
    mini::vector<int> mods_states() const { mini::vector<int> v; for (int k = 0; k < mods.nmods; k++) v.push_back(mods.mods[k].enabled); return v; }
    void mod_set(int k, bool on) {
        if (k < 0 || k >= mods.nmods || (bool)mods.mods[k].enabled == on) return;
        auto en = mods_states();
        en[k] = on;
        mini::string t = mod_title(k);
        if (mods_write(mods_ids(), en)) flash(t + (on ? ": on" : ": off") + " (applies on the next Play)");
    }
    void mods_all(bool on) {
        if (!mods.nmods) return;
        mini::vector<int> en;
        for (int k = 0; k < mods.nmods; k++) en.push_back(on);
        if (mods_write(mods_ids(), en)) {
            forget_mods_before();
            flash(on ? "All mods on" : "All mods off: the game starts with its own files");
        }
    }
    // [UIT 0062] Disable Mods remembers which were on (mods/.uit-mods-before-disable.txt, a name per line; a dot name, so
    // no mod and no game file); Enable Mods turns those back on (plus any turned on since) and forgets the list.
    mini::string mods_before_path() const { return join(trim_slash(mods_dir()), ".uit-mods-before-disable.txt"); }
    bool mods_any_on() const { for (int k = 0; k < mods.nmods; k++) if (mods.mods[k].enabled) return true; return false; }
    // [UIT 0175] the built-in cheats (Game > Cheats) count as mods here: Disable Mods turns them off too and remembers
    // them in the same file as "::TOTK_CHEAT_..." lines (no folder name has a colon), Enable Mods turns them back on.
    static constexpr const char *kCheatKeys[] = {"TOTK_CHEAT_DURABILITY", "TOTK_CHEAT_AMIIBO", "TOTK_CHEAT_STAMINA", "TOTK_CHEAT_ARROWS"};   // [UIT 0344, 0345]
    mini::vector<mini::string> cheats_on_now() const {
        mini::vector<mini::string> o;
        for (const char *k : kCheatKeys) { int i = idx(k); if (i >= 0 && val(i).b) o.push_back(k); }
        return o;
    }
    mini::vector<mini::string> before_lines() const {
        mini::vector<mini::string> o;
        SDL_PathInfo pi;
        if (!SDL_GetPathInfo(mods_before_path().c_str(), &pi)) return o;
        for (auto &l : split(read_text(mods_before_path()), '\n')) {
            mini::string q = l;
            while (!q.empty() && (q.back() == '\r' || q.back() == ' ')) q.pop_back();
            if (!q.empty()) o.push_back(q);
        }
        return o;
    }
    mini::vector<mini::string> cheats_before_disable() const {   // the remembered cheats this launcher knows
        mini::vector<mini::string> o;
        for (auto &q : before_lines())
            for (const char *k : kCheatKeys) if (q == mini::string("::") + k && idx(k) >= 0) { o.push_back(k); break; }
        return o;
    }
    void forget_mods_before() {   // the mods' part goes; remembered cheats stay until Enable Mods
        mini::string keep;
        for (auto &c : cheats_before_disable()) keep += "::" + c + "\n";
        if (keep.empty()) SDL_RemovePath(mods_before_path().c_str());
        else SDL_SaveFile(mods_before_path().c_str(), keep.data(), keep.size());
    }
    void cheat_set(const mini::string &k, bool on) {
        int i = idx(k.c_str());
        if (i < 0) return;
        Value v = val(i);
        v.kind = Value::Normal;
        v.b = on;
        set(i, v);
    }
    mini::vector<mini::string> mods_before_disable() const {   // the remembered names that are still installed
        mini::vector<mini::string> o;
        for (auto &q : before_lines()) {
            if ((q.size() > 1 && q[0] == ':' && q[1] == ':')) continue;   // a cheat
            for (int k = 0; k < mods.nmods; k++) if (q == mods.mods[k].name) { o.push_back(q); break; }
        }
        return o;
    }
    bool mods_before_has_mods() const {   // the file names any mod (installed or not): else Enable Mods leaves mods alone
        for (auto &q : before_lines()) if (!(q.size() > 1 && q[0] == ':' && q[1] == ':')) return true;
        return false;
    }
    void mods_vanilla() {
        auto cheats = cheats_on_now();
        if (!mods.nmods && cheats.empty() && cheats_before_disable().empty()) return;
        mini::vector<int> en;
        if (mods_any_on() || !cheats.empty()) {
            mini::string keep;
            int n = 0;
            for (int k = 0; k < mods.nmods; k++) if (mods.mods[k].enabled) keep += mini::string(mods.mods[k].name) + "\n", n++;
            auto remember = cheats;   // plus cheats remembered by an earlier Disable and not turned back on since (All on keeps them)
            for (auto &c : cheats_before_disable()) {
                bool have = false;
                for (auto &q : remember) have = have || q == c;
                if (!have) remember.push_back(c);
            }
            for (auto &c : remember) keep += "::" + c + "\n";
            SDL_CreateDirectory(trim_slash(mods_dir()).c_str());   // no mods yet: the folder may not exist
            if (!SDL_SaveFile(mods_before_path().c_str(), keep.data(), keep.size())) {
                message("Could not disable mods", "Could not write " + mods_before_path() + " (" + SDL_GetError() + "), so the mods that are on "
                        "could not be remembered. Nothing was changed. Is the mods folder read-only?");
                return;
            }
            for (auto &c : cheats) cheat_set(c, false);
            for (int k = 0; k < mods.nmods; k++) en.push_back(0);
            mini::string what = n && !remember.empty() ? plural(n, "mod", "mods") + " and " + plural((long long)remember.size(), "cheat", "cheats")
                              : n ? plural(n, "mod", "mods") : plural((long long)remember.size(), "cheat", "cheats");
            if (!n || mods_write(mods_ids(), en))
                flash("Mods disabled: Play starts the unmodified game. Enable Mods turns the " + what + " back on");
            if (!n) build_items();
            return;
        }
        auto back = mods_before_disable();
        auto cback = cheats_before_disable();
        bool touch_mods = mods.nmods && (mods_before_has_mods() || cback.empty());   // only cheats remembered: the mods stay as they are
        for (int k = 0; k < mods.nmods; k++) {
            bool b = back.empty();
            for (auto &q : back) b = b || q == mods.mods[k].name;
            en.push_back(b);
        }
        for (auto &c : cback) cheat_set(c, true);
        if (!touch_mods || mods_write(mods_ids(), en)) {
            SDL_RemovePath(mods_before_path().c_str());
            mini::string m = !touch_mods ? mini::string("Mods enabled: ")
                           : back.empty() ? "Mods enabled: all " + num(mods.nmods) + " on"
                                          : "Mods enabled: the " + plural((long long)back.size(), "mod", "mods") + " from before are on again";
            if (!cback.empty()) m += (touch_mods ? mini::string(", ") : mini::string()) + "the " + plural((long long)cback.size(), "cheat", "cheats") + " from before " + (cback.size() == 1 ? "is" : "are") + " on again";
            flash(m);
            build_items();
        }
    }
    void mod_move(int k, int dir_) {   // dir_ -1: up (higher priority), +1: down
        int to = k + dir_;
        if (k < 0 || k >= mods.nmods) return;
        if (to < 0 || to >= mods.nmods) { flash(dir_ < 0 ? "Already the top mod: it wins every file it shares" : "Already the bottom mod"); return; }
        auto ord = mods_ids(), en = mods_states();
        mini::swap(ord[k], ord[to]);
        mini::swap(en[k], en[to]);
        mods_focus = mods.mods[k].name;
        mods_write(ord, en);      // mods_reload keeps grab on the same mod by name (grab still holds its old place here)
    }
    void mods_install(const mini::vector<mini::string> &src, const char *op) {
        if (tab != TAB_MODS) switch_tab(TAB_MODS);
        mini::string args = mini::string(" ") + op;
        for (const mini::string &s : src) args += " " + quote(trim_slash(s));   // "C:\x\" would escape the quote
        mini::string logs = join(dir, "logs");
        SDL_CreateDirectory(logs.c_str());
        task_prog = join(logs, "mods-progress.json");
        SDL_RemovePath(task_prog.c_str());
        mini::string md = trim_slash(mods_dir());
        args += " --mods " + quote(md) + " --progress " + quote(task_prog);
        if (mini::string(op) == "inbox") args += " --inbox " + quote(trim_slash(inbox_dir()));
        mods_op = op;
        mini::string what = src.size() == 1 ? base_of(src[0]) : plural((long long)src.size(), "item", "items");
        run_helper(T_Mods, "mods.py", args, mods_op == "inbox" ? "Installing from the inbox" : "Installing " + what,
                   "Reading " + what + "...");
    }
    void mod_remove(int k) {
        if (k < 0 || k >= mods.nmods) return;
        mini::string name = mods.mods[k].name, md = trim_slash(mods_loaded);
        confirm("Uninstall " + mod_title(k) + "?",
                "Deletes its " + plural(mods.mods[k].nfiles, "file", "files") + " (" + fmt_bytes(mods.mods[k].bytes) + ") and the folder\n" +
                join(md, name) + "\n\nThe game's own files are not touched. To keep it but not load it, turn it off instead.",
                "Uninstall", true, [this, name, md] {
                    mods_op = "remove";
                    mods_focus.clear();
                    run_helper(T_Mods, "mods.py", " remove " + quote(name) + " --mods " + quote(md), "Uninstalling " + name, "Removing files...");
                });
    }
    void mods_done(int code) {
        auto ls = split(read_text(task_out), '\n');
        mini::vector<mini::pair<mini::string, mini::string>> rows;
        mini::string notes, errors, first, removed, undone;
        mini::vector<mini::string> placed;
        int ok = 0, bad = 0, nundone = 0;
        bool empty = false;
        for (auto &l : ls) {
            auto f = split(l, '\t');
            if (f[0] == "placed" && f.size() >= 3) placed.push_back(f[2]);
            else if (f[0] == "undone" && f.size() >= 3) { nundone++; undone += (undone.empty() ? "" : ", ") + f[1] + (f[2] == "restored" ? " (the copy from before)" : ""); }
            else if (f[0] == "installed" && f.size() >= 6) {
                ok++;
                if (first.empty()) first = f[1];
                mini::string st = f[4] == "updated" ? "updated, same place" : f[4] == "off" ? "off (a variant)" : ok == 1 ? "on, top of the list" : "on";
                rows.push_back({f[1], st + " \xC2\xB7 " + plural(atoll(f[2].c_str()), "file", "files") + " \xC2\xB7 " + fmt_bytes((uint64_t)atoll(f[3].c_str()))});
                mini::string nt;   // the "placed by file name" part is said in plain words below
                for (auto &part : split(f[5], ';')) {
                    mini::string q = part;
                    while (!q.empty() && q[0] == ' ') q = q.substr(1);
                    if (!q.empty() && q.compare(0, 19, "placed by file name") != 0) nt += (nt.empty() ? "" : "; ") + q;
                }
                if (!nt.empty()) notes += f[1] + ": " + nt + "\n";
            } else if (f[0] == "error" && f.size() >= 3) {
                bad++;
                rows.push_back({f[1], "not installed"});
                errors += f[2] + "\n\n";
            } else if (f[0] == "removed" && f.size() >= 2) removed = f[1];
            else if (f[0] == "empty") empty = true;
        }
        mods_reload();
        inbox_scan();
        if (mods_op == "undo") {
            if (nundone && errors.empty()) {
                flash("Undone: " + undone + (nundone == 1 && undone.find("(the copy") == mini::string::npos ? " removed" : "") + ", load order as before");
                return;
            }
            message(nundone ? "Undone, with a problem" : "Could not undo", errors.empty() ? last_lines(task_out, 6) : errors);
            return;
        }
        if (mods_op == "remove") {
            if (!removed.empty()) { flash(removed + " uninstalled"); return; }
            message("Could not uninstall", errors.empty() ? last_lines(task_out, 6) : errors);
            return;
        }
        if (empty) { message("The inbox is empty", "Put mod downloads (.zip, .7z, .rar or a mod folder) in\n" + inbox_dir() + "\n\nthen press Install from mods-inbox again."); return; }
        if (!ok && !bad) {
            message("Could not install", (code ? last_lines(task_out, 8) : mini::string("The installer gave no result.")) +
                    "\n\nThe Python command is in Advanced > Updates and reports.");
            mini::string l = task_out;
            modal.alt = "Open log";
            modal.on_alt = [l] { open_path(l); };
            return;
        }
        if (!first.empty()) {
            for (int i = 0; i < (int)items.size(); i++)
                if (items[i].kind == Item::Mod && first == mods.mods[items[i].idx].name) focus[tab] = i, follow = true;
        }
        mini::string title = !bad ? (ok == 1 ? "Mod installed" : plural(ok, "mod", "mods") + " installed")
                           : !ok ? "Could not install" : num(ok) + " installed, " + num(bad) + " not";
        mini::string body;
        if (ok) body = ok == 1 ? first + " is on top of the load order, so it wins any file it shares with another mod. It applies the next time you press Play."
                               : "The new mods are on top of the load order. They apply the next time you press Play.";
        if (!placed.empty()) {           // placed by file name: say where, in plain words, and offer Undo right here
            if (!bad && ok == 1) title = placed.size() == 1 ? "Game file placed" : "Game files placed";
            body = placed_text(placed) + "\n\nThe game has exactly one file with " + (placed.size() == 1 ? "that name" : "each name") +
                   ", so that is the one it replaces. " + (ok == 1 ? "Installed as the mod " + first + ", on top of the load order. " : mini::string()) +
                   "It applies the next time you press Play.\n\nNot what you meant? Undo removes " + (ok == 1 ? mini::string("it") : mini::string("this install")) +
                   " and puts the mods folder and load order back as they were.";
        }
        if (!notes.empty()) body += "\n\n" + notes;
        while (!errors.empty() && errors.back() == '\n') errors.pop_back();
        if (!errors.empty()) body += (body.empty() ? "" : "\n\n") + errors;
        if (ok && !mods_on()) body += "\n\nLoad mods is off (Mod settings, below the list): turn it on to load them.";
        if (mods_op == "inbox") body += "\n\nInstalled items moved to mods-inbox\\installed, the others to mods-inbox\\failed with a note.";
        while (!body.empty() && (body.back() == '\n' || body.back() == ' ')) body.pop_back();
        message(title, body);
        modal.rows = rows;
        if (!placed.empty()) {
            mini::string md = trim_slash(mods_loaded);
            modal.alt = "Undo";
            modal.on_alt = [this, md] {
                mods_op = "undo";
                mods_focus.clear();
                run_helper(T_Mods, "mods.py", " undo --mods " + quote(md), "Undoing the install", "Putting the mods folder back...");
            };
        }
    }
    void drop_done() {   // files dropped on the window: a source package installs an update, anything else is a mod
        mini::vector<mini::string> f = dropped;
        dropped.clear();
        if (f.empty()) return;
        if (inst.on) { if (modal.kind == Modal::None && !inst.ask) inst_drop(f); return; }   // [UIT 0433]
        if (running) { flash("Close the game first"); return; }
        if (task_kind != T_None || modal.kind != Modal::None) { flash("Finish the open dialog first, then drop it again"); return; }
        mini::string b = base_of(f[0]), low;
        for (char ch : b) low += (char)SDL_tolower((unsigned char)ch);
        if (f.size() == 1 && low.compare(0, 18, "ultrainstincttears") == 0 && low.size() > 4 && low.compare(low.size() - 4, 4, ".zip") == 0 &&
            low.find("-src") != mini::string::npos) { update_start(f[0]); return; }
        mods_install(f, "install");
    }
    void pick_mod(bool folder) {
        static const SDL_DialogFileFilter f[] = {{"Mods (zip, 7z, rar, or a game file)", "zip;7z;rar;tar;tgz;gz;zs"},
                                                     {"All files", "*"}};
        if (!pick_mu) pick_mu = SDL_CreateMutex();
        pick_kind = P_Mod;
        if (folder) SDL_ShowOpenFolderDialog(picked_cb, this, win, nullptr, false);
        else SDL_ShowOpenFileDialog(picked_cb, this, win, f, 2, nullptr, true);
    }

    void play(bool log, bool ask = true) {
        if (running) { flash("Ultra Instinct Tears is already running"); return; }
        if (task_kind == T_Install) { flash("An update is being installed: play when it is done"); return; }
        if (task_kind == T_Rebuild) { flash("The game is being rebuilt: play when it is done"); return; }   // [UIT 0389]
        if (task_kind == T_Download) { flash("An update is being downloaded: play when it is done"); return; }   // [UIT 0281]
        if (task_kind == T_Scan) { flash("Looking for an update: play when it is done"); return; }
        if (task_kind == T_Mods) { flash("A mod is being installed: play when it is done"); return; }
        save_now();
        exe_found = file_exists(exe);
        auto rc = ask && exe_found && task_kind == T_None ? rebuild_changes() : mini::vector<int>();
        if (!rc.empty() && rebuild_sig() != rebuild_skip) {   // [UIT 0389] once per set of changes; "Play without them" is remembered
            modal = Modal();
            modal.kind = Modal::Confirm;
            modal.title = "Some changes need the game to be rebuilt";
            modal.body = rebuild_names(rc) + (rc.size() == 1 ? " only takes" : " only take") + " effect after the game is rebuilt. "
                         "Your saves and settings are kept. You can also play now without "
                         + (rc.size() == 1 ? "it" : "them") + " and rebuild later from About > Rebuild the game.";
            modal.ok = "Rebuild now", modal.alt = "Play without them", modal.cancel = "Cancel";
            modal.on_ok = [this] { rebuild_run(); };
            modal.on_alt = [this, log] { rebuild_skip = rebuild_sig(); play(log, false); };
            modal.open_t = (float)now;
            return;
        }
        if (!exe_found) {
            message("UltraInstinctTears.exe not found", "The launcher looks for UltraInstinctTears.exe in its own folder:\n" + dir +
                    "\n\nBuild the game first (setup.bat in the game folder), then start the launcher from that folder.");
            return;
        }
        mini::string logp, err;
        if (log) {
            mini::string logs = join(dir, "logs");
            SDL_CreateDirectory(logs.c_str());
            logp = join(logs, "ultrainstincttears-" + timestamp() + ".log");
        }
        ucheck_stop("Play was pressed");   // [UIT 0320] before the game starts: the network stays quiet while it runs
        mini::string backed = backup_saves();
        if (!start_game(exe, dir, logp, &game, &err)) { message("Could not start the game", err); return; }
        running = true;
        game_started = now;
        last_log = logp;
        last_run = (log ? "Running, logging to " + logp : mini::string("Running")) + backed;
        SDL_MinimizeWindow(win);
    }

    // [UIT 0347] Game > Saves > Save backups (TOTK_SAVE_BACKUPS, 10 by default, 0 = off): the save folder zipped into
    // backups\ in the game folder before the game starts, the newest N kept. Never more than a few seconds (it gives up
    // and the game starts anyway); the saves themselves are only read. Returns a note for the status line.
    // [UIT 0481] the save / profile folder the game uses (Advanced > Data folders > Save folder; default userdata)
    mini::string saves_dir() {
        int si = idx("saves");
        mini::optional<mini::string> r = si >= 0 ? raw(si) : mini::optional<mini::string>();
        mini::string saves = r && !r->empty() && *r != "-" ? *r : mini::string("userdata");
        bool abs = saves[0] == '/' || saves[0] == '\\' || (saves.size() > 1 && saves[1] == ':');
        return abs ? saves : join(dir, saves);
    }
    // [UIT 0481] the play time the game counted (<saves>/playtime.txt), read again every few seconds; "" when none
    mini::string pt_shown;
    Uint64 pt_read = 0;
    const mini::string &play_time_text() {
        Uint64 now = SDL_GetTicks();
        if (pt_read && now - pt_read < 3000) return pt_shown;
        pt_read = now ? now : 1;
        mini::string t = read_text(join(saves_dir(), "playtime.txt"));
        uint64_t secs = 0;
        pt_shown.clear();
        if (!t.empty() && uit_pt_parse(t.c_str(), t.size(), &secs)) {
            char b[32];
            uit_pt_text(b, secs);
            pt_shown = mini::string("Played ") + b;
        }
        return pt_shown;
    }
    mini::string backup_saves() {
        int i = idx("TOTK_SAVE_BACKUPS");
        int keep = i >= 0 ? (int)val(i).num : 10;
        if (keep <= 0) return "";
        int si = idx("saves");
        mini::optional<mini::string> r = si >= 0 ? raw(si) : mini::optional<mini::string>();
        mini::string saves = r && !r->empty() && *r != "-" ? *r : mini::string("userdata");   // the game's default
        bool abs = saves[0] == '/' || saves[0] == '\\' || (saves.size() > 1 && saves[1] == ':');
        if (!abs) saves = join(dir, saves);
        Uint64 t0 = SDL_GetTicks();
        SaveBackup b = save_backup(saves, join(dir, "backups"), keep, 5.0);
        unsigned ms = (unsigned)(SDL_GetTicks() - t0);
        switch (b.result) {
        case SaveBackup::Made:
            SDL_Log("save backup: %s in %u ms (%d older removed)", b.file.c_str(), ms, b.removed);
            return " \xC2\xB7 saves backed up";
        case SaveBackup::Unchanged:
            SDL_Log("save backup: saves unchanged since %s", b.file.c_str());
            return " \xC2\xB7 saves unchanged since the last backup";
        case SaveBackup::NoSaves: SDL_Log("save backup: no saves in %s yet", saves.c_str()); return "";
        case SaveBackup::Skipped:
            SDL_Log("save backup: skipped after %u ms: %s", ms, b.why.c_str());
            flash("Saves not backed up: " + b.why);
            return " \xC2\xB7 saves not backed up";
        default: return "";
        }
    }

    void poll_game() {
        if (!running || fake_running || game.running()) return;
        running = false;
        int code = game.exit_code;
        int end = uit_game_end(code, now - game_started);
        if (end == UIT_END_RESTART) {
            // [UIT 0294] Overlay > Restart game: the same way again (Play, or Play with log: a new log), with the settings
            // the game saved (ultrainstincttears.cfg read again first, so the launcher does not write its older copy)
            bool log = !last_log.empty();
            reload_if_changed();
            play(log, false);   // [UIT 0389] no rebuild question in the middle of a restart
            if (running) { flash("Restarting the game"); return; }
            last_run = "Restart from the in-game overlay: the game could not be started again";   // play said why
        }
        SDL_RestoreWindow(win);
        SDL_RaiseWindow(win);
        if (end == UIT_END_RESTART) {   // not started again: play() has said why
        } else if (end == UIT_END_RESTART_SKIPPED) {
            last_run = "Last run ended normally";
            flash("The game asked to restart right after starting: not restarted");
        } else if (code == 0) {
            last_run = "Last run ended normally";
            flash("The game closed normally");
        } else {
            char hex[32];
            snprintf(hex, sizeof hex, "0x%08X", (unsigned)code);
            last_run = mini::string("Last run ended with code ") + hex;
            mini::string body = mini::string("UltraInstinctTears.exe exited with code ") + hex + ".";
            if (!last_log.empty()) body += "\n\nThe log is in\n" + last_log;
            else body += "\n\nUse Play with log next time to keep a log file for a bug report.";
            message("The game closed with an error", body);
            if (!last_log.empty()) {
                mini::string lp = last_log;
                modal.alt = "Open log";
                modal.on_alt = [lp] { open_path(lp); };
            }
        }
        if (!last_log.empty()) last_run += " \xC2\xB7 log saved";
    }

    void message(const mini::string &title, const mini::string &body) {
        modal = Modal();
        modal.kind = Modal::Message;
        modal.title = title, modal.body = body, modal.ok = "OK";
        modal.open_t = (float)now;
    }

    // [UIT 0270] the first open (TOTK_UI_CONFIRM not in the cfg yet): which button confirms. Mouse: click a picture or
    // a button; keyboard: Left / Right and Enter; controller: press the button that should confirm (the bottom one picks
    // Standard, the right one Follow the game), or move with the d-pad. Esc (or closing the window) asks again next time.
    bool confirm_unasked() const {
        int i = idx("TOTK_UI_CONFIRM");
        return i >= 0 && S[i].ask && !raw(i);
    }
    void ask_confirm_layout() {
        int i = idx("TOTK_UI_CONFIRM");
        if (i < 0) return;
        modal = Modal();
        modal.kind = Modal::Confirm;
        modal.ask_confirm = true;
        modal.title = "Which button should confirm?";
        modal.alt = "Standard", modal.ok = "Follow the game";      // buttons left to right: alt, ok
        modal.on_alt = [this, i] { pick_confirm(i, "standard"); };
        modal.on_ok = [this, i] { pick_confirm(i, "game"); };
        modal.focus = 2;
        modal.open_t = (float)now;
    }
    void pick_confirm(int i, const char *v) {
        Value nv;
        for (int k = 0; k < (int)S[i].choices.size(); k++) if (S[i].choices[k].value == v) nv.index = k;
        set(i, nv);
        save_at = 0;
        flash(mini::string(confirm_game() ? "Follow the game" : "Standard") + ": " + ok_name() + " confirms, " + back_name() +
              " goes back. Change it in Game > Controller > Confirm button (menus).");
        if (setup_after_confirm) { setup_after_confirm = false; setup_ask(0); }   // [UIT 0570]
    }

    // [UIT 0570] First start: the questions after "Which button should confirm?", one screen each in the same style. Without
    // them a new player got the Switch's 30 FPS in a window and had to find the settings. Every answer is an ordinary
    // setting (saved at once, changed later in its tab); a setting the cfg already has is not asked about; Skip leaves
    // the rest as they are. Asked only on the first open, never after an update.
    bool setup_after_confirm = false;
    enum { SETUP_QUESTIONS = 4 };
    void setup_set(const char *key, const char *v) {
        int i = idx(key);
        if (i < 0) return;
        set(i, mini::string(v) == "-" ? default_value(S[i]) : read_value(S[i], mini::string(v)));
        save_at = 0;
    }
    bool setup_open(const char *key) const { int i = idx(key); return i >= 0 && !raw(i); }
    void setup_ask(int n) {
        mini::vector<Modal::Pick> p;
        mini::string title, body;
        auto add = [&](const char *t, const mini::string &d, const char *tag, const char *key, const char *v) {
            mini::string k = key, val_ = v;
            p.push_back({t, d, tag, [this, k, val_, n] { setup_set(k.c_str(), val_.c_str()); setup_ask(n + 1); }});
        };
        for (; n < SETUP_QUESTIONS && p.empty(); n++) {
            if (n == 0 && setup_open("TOTK_FPS")) {
                title = "Frame rate";
                add("60 FPS", "Best for most PCs", "Recommended", "TOTK_FPS", "60");
                add("90 FPS", "Needs a 90 Hz screen (experimental)", "", "TOTK_FPS", "90");
                add("120 FPS", "Needs a fast PC and a 120 Hz screen (experimental)", "", "TOTK_FPS", "120");
                add("30 FPS", "Same as the Switch", "", "TOTK_FPS", "30");
            } else if (n == 1 && setup_open("TOTK_FULLSCREEN")) {
                title = "Screen";
                add("Fullscreen", "", "Recommended", "TOTK_FULLSCREEN", "1");
                add("Window", "F11 switches while you play", "", "TOTK_FULLSCREEN", "-");
            } else if (n == 2 && setup_open("TOTK_UPSCALER")) {
                title = "Upscaler";
                if (want_dlss()) add("NVIDIA DLSS", "Sharpest" + (gpu.name.empty() ? mini::string() : ", on your " + gpu.name), "Recommended", "TOTK_UPSCALER", "dlss");
                add("AMD FSR 1", "Works on every graphics card", want_dlss() ? "" : "Recommended", "TOTK_UPSCALER", "fsr");
                add("Off", "Softer at 4K", "", "TOTK_UPSCALER", "off");
            } else if (n == 3 && gpu.nvidia && setup_open("TOTK_NV_PRESENT") && idx("TOTK_FULLSCREEN") >= 0 && tok(idx("TOTK_FULLSCREEN")) == "1") {
                title = "Try NVIDIA's faster fullscreen?";
                body = "Changes one NVIDIA driver setting, for this game only. It gave about 8% more frames on an RTX 3080 Ti at 4K.";
                add("Turn it on", "If the picture stutters or flickers: Settings > Graphics > More display settings", "", "TOTK_NV_PRESENT", "1");
                add("Not now", "", "", "TOTK_NV_PRESENT", "-");
            }
        }
        if (p.empty()) { setup_done(); return; }
        modal = Modal();
        modal.kind = Modal::Confirm;
        modal.title = title, modal.body = body;
        modal.picks = mini::move(p);
        modal.cancel = "Skip the questions", modal.ok = "";
        modal.on_cancel = [this] { flash("These are all in Settings"); };
        modal.focus = Modal::PICK;
        modal.open_t = (float)now;
    }
    void setup_done() {
        modal = Modal();
        modal.kind = Modal::Confirm;
        modal.title = "You're ready to play";
        modal.body = "These are saved. Change them any time in the Graphics and Performance tabs. Press Play when you're ready.";
        for (const char *k : {"TOTK_FPS", "TOTK_FULLSCREEN", "TOTK_UPSCALER", "TOTK_NV_PRESENT"}) {
            int i = idx(k);
            if (i >= 0 && (raw(i) || k != mini::string("TOTK_NV_PRESENT"))) modal.rows.push_back({S[i].name, shown(i)});
        }
        modal.ok = "Done";
        modal.open_t = (float)now;
    }
    mini::string ask_confirm_body() const {
        return "For this launcher and the in-game menu. The game's own buttons stay the same.\n\n"
               "Standard: " + face_name("south") + " confirms, " + face_name("east") + " goes back\n"
               "Like the game: " + face_name("east") + " confirms, " + face_name("south") + " goes back\n\n"
               "On a controller, press the one you want.";
    }

    void confirm(const mini::string &title, const mini::string &body, const mini::string &ok, bool danger,
                 mini::function<void()> fn) {
        modal = Modal();
        modal.kind = Modal::Confirm;
        modal.title = title, modal.body = body, modal.ok = ok, modal.cancel = "Cancel";
        modal.danger = danger;
        modal.on_ok = mini::move(fn);
        modal.focus = danger ? 1 : 0;      // button ids: 0 ok, 1 cancel; destructive ones start on Cancel
        modal.open_t = (float)now;
    }

    void edit(int i) {
        modal = Modal();
        modal.kind = Modal::Edit;
        modal.setting = i;
        modal.title = S[i].name;
        Value v = val(i);
        if (v.kind == Value::Custom || S[i].type == Type::Text) modal.buf = v.text;
        else if (v.kind == Value::Normal && (S[i].type == Type::Int || S[i].type == Type::Float)) modal.buf = fmt_num(S[i], v.num);
        modal.open_t = (float)now;
        SDL_StartTextInput(win);
    }

    void edit_done() {
        if (modal.setting < 0) {   // [UIT 0475] a save field: its own check
            mini::string t = modal.buf, err;
            while (!t.empty() && t.back() == ' ') t.pop_back();
            while (!t.empty() && t.front() == ' ') t.erase(0, 1);
            auto fn = modal.on_text;
            if (!fn) { close_modal(); return; }
            if (fn(t, &err)) close_modal();
            else modal.error = err;
            return;
        }
        int i = modal.setting;
        const Setting &s = S[i];
        mini::string t = modal.buf;
        while (!t.empty() && t.back() == ' ') t.pop_back();
        while (!t.empty() && t.front() == ' ') t.erase(0, 1);
        if (s.type == Type::Int || s.type == Type::Float) {
            if (t.empty()) { set(i, default_value(s)); close_modal(); return; }
            char *end = nullptr;
            double v = strtod(t.c_str(), &end);
            if (end == t.c_str() || *end || v < s.min - 1e-9 || v > s.max + 1e-9 || (s.type == Type::Int && v != mini::floor(v))) {
                modal.error = "Enter a " + mini::string(s.type == Type::Int ? "whole number" : "number") + " from " +
                              fmt_num(s, s.min) + " to " + fmt_num(s, s.max) + ", or leave it empty for the default.";
                return;
            }
            Value nv;
            nv.num = v;
            set(i, nv);
        } else {
            Value nv;
            nv.text = t;
            set(i, nv);
        }
        close_modal();
    }

    void close_modal(bool force = false) {
        if (modal.busy && !force) return;   // a helper is still running: its dialog stays until it is done
        if (modal.kind == Modal::Edit) SDL_StopTextInput(win);
        if (modal.kind == Modal::Bind) trig_down[0] = trig_down[1] = true;   // a held trigger does not page on release
        modal = Modal();
    }

    void reset_all() {
        mini::vector<mini::pair<mini::string, mini::string>> rows;
        for (int i = 0; i < (int)S.size(); i++)
            if (S[i].key.rfind("TOTK_", 0) == 0 && modified(i))
                rows.push_back({S[i].name, shown(i) + "  \xE2\x86\x92  " + display(S[i], default_value(S[i]))});
        if (rows.empty()) { flash("Every setting is already at its default"); return; }
        confirm("Reset all settings?", mini::to_string(rows.size()) + (rows.size() == 1 ? " setting goes" : " settings go") +
                " back to the game's default. Data folders are kept.", "Reset all", true, [this] {
            for (int i = 0; i < (int)S.size(); i++)
                if (S[i].key.rfind("TOTK_", 0) == 0 && modified(i)) set(i, default_value(S[i]));
            flash("All settings reset to defaults");
        });
        modal.rows = rows;
    }

    void apply_recommended() {
        mini::vector<int> change;
        mini::vector<mini::pair<mini::string, mini::string>> rows;
        for (int i = 0; i < (int)S.size(); i++) {
            if (!S[i].hasRecommended) continue;
            if (S[i].key == "TOTK_DLSS_MODE" && !want_dlss()) continue;
            Value r = recommended(i);
            if (same(S[i], val(i), r)) continue;
            change.push_back(i);
            rows.push_back({S[i].name, shown(i) + "  \xE2\x86\x92  " + display(S[i], r)});
        }
        if (change.empty()) { flash("Already using the recommended settings"); return; }
        mini::string why = gpu.name.empty() ? "" : gpu.name + ". ";
        why += want_dlss() ? "DLSS Quality (DLSS files found)" : dll ? "FSR 1 (DLSS needs an RTX card)" : "FSR 1 (no DLSS files in the game folder)";
        why += ", 60 FPS, shader warm-up (the shaders you have seen), texture streaming and controller vibration on, fullscreen, and the troubleshooting checks off. Nothing else changes.";
        confirm("Use the recommended settings?", why, "Apply", false, [this, change] {
            for (int i : change) set(i, recommended(i));
            flash("Recommended settings applied");
        });
        modal.rows = rows;
    }

    void press_button(int b) {
        switch (b) {
        case B_Play: play(false); break;
        case B_PlayLog: play(true); break;
        case B_Recommend: apply_recommended(); break;
        case B_ResetAll: reset_all(); break;
        case B_OpenFolder: open_path(dir); break;
        case B_OpenCfg:
            if (!cfg.exists) { save_at = 0; save_now(); }
            open_path(cfg.path);
            break;
        case B_OpenLogs: {
            mini::string logs = join(dir, "logs");
            SDL_CreateDirectory(logs.c_str());
            open_path(logs);
            break;
        }
        case B_Update: update_start(); break;
        case B_Report: report_start(); break;
        case B_Speed: pgo_start(); break;
        case B_Bench: bench_compare(); break;
        case B_Rebuild: rebuild_start(); break;
        case B_Backups: {
            mini::string b = join(dir, "backups");
            SDL_CreateDirectory(b.c_str());
            open_path(b);
            break;
        }
        case B_ModFile: if (!running) pick_mod(false); break;
        case B_ModFolder: if (!running) pick_mod(true); break;
        case B_ModInbox: mods_install({}, "inbox"); break;
        case B_ModAllOn: mods_all(true); break;
        case B_ModAllOff: mods_vanilla(); break;
        case B_ModOpen: {
            mini::string md = mods_dir();
            SDL_CreateDirectory(md.c_str());
            open_path(md);
            break;
        }
        case B_GoMods: switch_tab(TAB_MODS); break;
        case B_Quit: if (sv_ask_quit()) break; confirm("Quit the launcher?", "", "Quit", false, [this] { quit = true; }); break;
        }
    }

    void toggle_group(const mini::string &k) {
        if (expanded.count(k)) expanded.erase(k); else expanded.insert(k);
        build_items();
    }

    void accept_item() {
        if (items.empty()) return;
        Item &it = items[focus[tab]];
        if (it.kind == Item::Button && it.idx == B_ResetGroup) { reset_group(it.gid); return; }
        if (it.kind == Item::Button && it.idx == B_SearchIn) { search_go(atoi(it.gid.c_str())); return; }
        if (it.kind == Item::Button) { press_button(it.idx); return; }
        if (it.kind == Item::Group) { toggle_group(it.gid); return; }
        if (it.kind == Item::Mod) { mod_set(it.idx, !mods.mods[it.idx].enabled); return; }
        if (it.kind == Item::Sv) { sv_accept(it.idx); return; }
        if (it.kind != Item::Row) return;
        int i = it.idx;
        const Setting &s = S[i];
        if (locked(i)) return;
        Value v = val(i);
        if (pad_on() && (s.type == Type::Choice || s.type == Type::Int || s.type == Type::Float) && !(s.key == "TOTK_DLSS_MODE" && !dll)) { pick = i; return; }   // [UIT 0598]
        switch (s.type) {
        case Type::Bool: v.b = !v.b; set(i, v); break;
        case Type::Choice: {
            if (s.key == "TOTK_DLSS_MODE" && !dll) break;
            if (v.kind == Value::Custom) { set(i, default_value(s)); break; }
            int n = (int)s.choices.size(), c = v.index;
            do c = (c + 1) % n; while (!choice_ok(i, c));
            v.index = c;
            set(i, v);
            break;
        }
        case Type::Pad: case Type::Key: open_bind(i); break;
        default: edit(i); break;
        }
    }

    void reset_item() {
        if (items.empty()) return;
        Item &it = items[focus[tab]];
        if ((it.kind == Item::Group || (it.kind == Item::Button && it.idx == B_ResetGroup))) { reset_group(it.gid); return; }
        if (it.kind == Item::Mod) { mod_remove(it.idx); return; }   // X / Del on a mod: uninstall (after a confirmation)
        if (it.kind != Item::Row || !modified(it.idx)) return;
        set(it.idx, default_value(S[it.idx]));
        flash(S[it.idx].name + " reset to default");
    }

    // Every setting of one group back to its default, after a confirmation listing them.
    void reset_group(const mini::string &g) {
        mini::vector<int> members, change;
        int changed = 0;
        group_count(g, &changed, &members);
        mini::vector<mini::pair<mini::string, mini::string>> rows;
        for (int i : members)
            if (modified(i)) {
                change.push_back(i);
                rows.push_back({S[i].name, shown(i) + "  \xE2\x86\x92  " + display(S[i], default_value(S[i]))});
            }
        mini::string name = group_label(g);
        if (change.empty()) { flash(name + ": already at the defaults"); return; }
        confirm("Reset " + lc_first(name) + "?", mini::to_string(change.size()) + (change.size() == 1 ? " setting goes" : " settings go") +
                " back to the default. Nothing else changes.", "Reset", true, [this, change, name] {
            for (int i : change) set(i, default_value(S[i]));
            flash(name + " reset to defaults");
        });
        modal.rows = rows;
    }

    static mini::string lc_first(mini::string n) {   // a group name inside a sentence: "Reset keyboard keys"
        if (n.size() > 1 && islower((unsigned char)n[1])) n[0] = (char)tolower((unsigned char)n[0]);   // "DLSS internals" stays
        return n;
    }
    mini::string group_label(const mini::string &g) const {
        size_t slash = g.rfind('/');
        mini::string n = slash == mini::string::npos ? g : g.substr(slash + 1);
        if (!n.empty() && n.back() == '+') n.pop_back();
        return n;
    }

    // ---------------------------------------------------------------- button bindings (Type::Pad / Type::Key)
    // Accept on a binding row opens a dialog that takes the next controller button or key. A button or key that
    // another Switch button already uses moves over; the other one takes this one's old binding (a swap), so every
    // Switch button keeps something to press unless you clear it on purpose.
    void open_bind(int i) {
        modal = Modal();
        modal.kind = Modal::Bind;
        modal.setting = i;
        modal.bind_pad = S[i].type == Type::Pad;
        modal.title = mini::string(modal.bind_pad ? "Controller" : "Keyboard") + ": Switch " + S[i].name;
        modal.open_t = (float)now;
        modal.bind_until = now + kBindSeconds;
    }

    mini::string bind_label(bool pad, const mini::string &t) const { return pad ? pad_label(t) : key_label(t); }

    mini::string bind_labels(int i) const {
        mini::vector<mini::string> l = bind_list(val(i).text, S[i].type == Type::Pad);
        if (l.empty()) return "nothing";
        mini::string out;
        for (size_t k = 0; k < l.size(); k++) out += (k ? " or " : "") + bind_label(S[i].type == Type::Pad, l[k]);
        return out;
    }

    void bind_set(int i, const mini::vector<mini::string> &l) {
        Value v;
        v.text = bind_join(l);
        set(i, v);
    }

    void bind_apply(const mini::string &token) {
        int i = modal.setting;
        if (i < 0 || modal.kind != Modal::Bind) return;
        bool pad = modal.bind_pad;
        mini::vector<mini::string> old = bind_list(val(i).text, pad);
        close_modal();
        mini::string what = bind_label(pad, token);
        if (old.size() == 1 && old[0] == token) { flash("Switch " + S[i].name + " already uses " + what); return; }
        mini::string moved;
        for (int j = 0; j < (int)S.size(); j++) {
            if (j == i || S[j].type != S[i].type) continue;
            mini::vector<mini::string> l = bind_list(val(j).text, pad);
            auto it = mini::find(l.begin(), l.end(), token);
            if (it == l.end()) continue;
            l.erase(it);
            if (l.empty()) l = old;                       // a swap: the other button takes this one's old binding
            bind_set(j, l);
            moved = "Switch " + S[j].name + " now uses " + bind_labels(j);
        }
        bind_set(i, {token});
        flash("Switch " + S[i].name + ": " + what + (moved.empty() ? "" : "  \xC2\xB7  " + moved));
    }

    void bind_clear() {
        int i = modal.setting;
        if (i < 0 || modal.kind != Modal::Bind) return;
        close_modal();
        bind_set(i, {});
        flash("Switch " + S[i].name + " is not bound " + (S[i].type == Type::Pad ? "on the controller" : "on the keyboard") +
              " now (Del / X on the row puts the default back)");
    }

    void bind_cancel(const char *why) {
        int i = modal.setting;
        close_modal();
        if (i >= 0) flash(mini::string(why) + ": Switch " + S[i].name + " is unchanged");
    }

    void bind_key(SDL_Scancode sc) {
        int k = uit_key_from_scancode(sc);
        if (k < 0) { modal.error = mini::string(SDL_GetScancodeName(sc)) + " is not a key the game can read. Pick another one."; return; }
        if (kUitKeys[k].stick) {
            modal.error = mini::string(kUitKeys[k].label) + (kUitKeys[k].sc == SDL_SCANCODE_W || kUitKeys[k].sc == SDL_SCANCODE_A || kUitKeys[k].sc == SDL_SCANCODE_S ||
                                                              kUitKeys[k].sc == SDL_SCANCODE_D ? " moves Link (the left stick)" : " moves the camera (the right stick)") +
                          ", so it cannot press a button. Pick another key.";
            return;
        }
        bind_apply(kUitKeys[k].token);
    }

    // [UIT 0454] a mouse button in the keyboard dialog (SDL button: 1 left, 2 middle, 3 right, 4 back, 5 forward)
    void bind_mouse(int b, bool from_script = false) {
        if (!from_script && now - modal.open_t < 0.3) return;   // the rest of the double click that opened it
        int k = uit_key_from_mouse(b);
        if (k < 0) { modal.error = "That mouse button is not one the game can read. Pick another one."; return; }
        bind_apply(kUitKeys[k].token);
    }
    bool on_modal_button(float x, float y) const {
        for (const Hit &h : modal_btns)
            if (x >= h.a.x && x < h.b.x && y >= h.a.y && y < h.b.y) return true;
        return false;
    }

    void bind_pad_button(int b) {
        for (int k = 0; k < UIT_PAD_INPUT_COUNT; k++)
            if (kUitPadInputs[k].button == b) { bind_apply(kUitPadInputs[k].token); return; }
    }

    void back() {
        if (tab == TAB_PLAY && focus[tab] >= kPlaySide) { focus[tab] = 0; return; }   // [UIT 0597] from the settings on the right: to Play
        if (tab == TAB_PLAY) { press_button(B_Quit); return; }
        if (tab == TAB_MODS && grab >= 0) { grab = -1; return; }
        if (searching()) { set_sfield(true); follow = true; return; }   // [UIT 0251] B / Esc on a result: back to the field
        if (tab == TAB_EXTRA && x_back()) return;
        if (tab == TAB_SAVES && sv_back()) return;   // [UIT 0475] one page up in the save editor
        if (!items.empty() && (items[focus[tab]].kind == Item::Row || items[focus[tab]].kind == Item::Button)) {   // inside an opened group: fold it
            mini::string k = items[focus[tab]].gid;
            if (!k.empty() && k.back() == '+' && expanded.count(k)) {
                expanded.erase(k);
                build_items();
                for (int g = 0; g < (int)items.size(); g++)
                    if (items[g].kind == Item::Group && items[g].gid == k) focus[tab] = g;
                return;
            }
            const Item &r = items[focus[tab]];
            if (r.kind == Item::Row && !S[r.idx].section.empty() && expanded.count(sec_gid(S[r.idx]))) {   // inside a section: fold it
                mini::string sg = sec_gid(S[r.idx]);
                expanded.erase(sg);
                build_items();
                for (int g = 0; g < (int)items.size(); g++)
                    if (items[g].kind == Item::Group && items[g].gid == sg) focus[tab] = g;
                return;
            }
        }
        if (pad_on() && set_page(tab)) { rail = true; return; }   // [UIT 0598] to the column on the left; B there: Play
        switch_tab(TAB_PLAY);
    }

    // [UIT 0597] Play: moving between its two sides. Items 0 Play, 1-3 the small buttons (in a row), then the right side (a list).
    static constexpr int kPlaySide = 4;
    bool play_move(const Action &a) {
        int &f = focus[tab], n = (int)items.size();
        bool row = f < n && items[f].kind == Item::Row;
        switch (a.a) {
        case A_Up: f = f == 0 ? (a.repeat ? 0 : n - 1) : f <= kPlaySide ? 0 : f - 1; return true;
        case A_Down: f = f == 0 ? 1 : f < kPlaySide ? kPlaySide : f + 1 < n ? f + 1 : a.repeat ? f : 0; return true;
        case A_Right:
            if (row) return pad_on();   // its value (with a controller: once picked)
            if (f == 0) f = kPlaySide;
            else if (f < kPlaySide) f++;
            return true;
        case A_Left:
            if (row && !pad_on()) return false;
            if (f >= kPlaySide) f = 0;
            else if (f > 1) f--;
            return true;
        case A_PageNext: f = kPlaySide; return true;
        case A_PagePrev: f = 0; return true;
        default: return false;
        }
    }

    void handle(const Action &a) {
        if (inst.on && inst_handle(a)) return;   // [UIT 0433] the installer's pages
        if (modal.kind != Modal::None) { handle_modal(a); return; }
        if (!pad_on()) rail = false, pick = -1;   // [UIT 0598]
        if (sosk) { handle_search_osk(a); return; }
        if (sfield) { handle_search_field(a); return; }
        if (a.a == A_Search) { open_search(); return; }
        if (sv_key(a)) return;   // [UIT 0581] sections, save, add, dye the set
        if (searching() && (a.a == A_Grab || a.a == A_ModUp || a.a == A_ModDown)) return;   // the load order moves in the full list only
        Item *it = items.empty() ? nullptr : &items[focus[tab]];
        if (grab >= 0 && tab == TAB_MODS) {   // moving a mod: up / down move it, A / B / Y drop it
            switch (a.a) {
            case A_Up: case A_ModUp: mod_move(grab, -1); return;
            case A_Down: case A_ModDown: mod_move(grab, 1); return;
            case A_Accept: case A_Back: case A_Grab: grab = -1; flash("Load order saved"); return;
            case A_TabPrev: case A_TabNext: case A_JumpTab: case A_Play: case A_PlayLog: grab = -1; break;
            default: return;
            }
        }
        if (pad_on() && pad_handle(a)) return;   // [UIT 0598]
        if (tab == TAB_PLAY && play_move(a)) return;   // [UIT 0597]
        bool on_mod = it && it->kind == Item::Mod;
        switch (a.a) {
        case A_Grab:
            if (on_mod && mods.nmods > 1) { grab = it->idx; flash("Moving " + mod_title(grab) + ": up / down, then A to drop"); }
            break;
        case A_ModUp: if (on_mod) mod_move(it->idx, -1); break;
        case A_ModDown: if (on_mod) mod_move(it->idx, 1); break;
        default: break;
        }
        if (on_mod && (a.a == A_Left || a.a == A_Right)) { if (!a.repeat) mod_set(it->idx, a.a == A_Right); return; }
        switch (a.a) {
        case A_Up:
            if (search_tab(tab) && a.repeat == 0 && focus[tab] == first_focusable()) { set_sfield(true); follow = true; break; }   // [UIT 0251] up from the top: the search
            move_focus(-1, a.repeat == 0);
            break;
        case A_Down: move_focus(1, a.repeat == 0); break;
        case A_Left:
        case A_Right:
            if (it && it->kind == Item::Row) step(it->idx, a.a == A_Left ? -1 : 1, a.repeat, a.fast);
            else if (it && it->kind == Item::Sv) sv_step(*it, a.a == A_Left ? -1 : 1, a.repeat);
            else if (it && it->kind == Item::Group) {
                bool open = expanded.count(it->gid) > 0;
                if ((a.a == A_Right) != open) toggle_group(it->gid);
            }
            break;
        case A_Accept: accept_item(); break;
        case A_Back: back(); break;
        case A_Reset: reset_item(); break;
        case A_TabPrev: step_tab(-1); break;
        case A_TabNext: step_tab(1); break;
        case A_JumpTab: if (a.n >= 0 && a.n < TAB_COUNT) switch_tab(kTabOrder[a.n]); break;
        case A_PagePrev: if (sv_rows_tab()) sv_page_rows(-1); else page(-1); break;
        case A_PageNext: if (sv_rows_tab()) sv_page_rows(1); else page(1); break;
        case A_Home: focus[tab] = 0; clamp_focus(); break;
        case A_End:
            focus[tab] = (int)items.size() - 1;
            if (!items.empty() && !items.back().focusable()) move_focus(-1, false);
            break;
        case A_Play: play(false); break;
        case A_PlayLog: play(true); break;
        default: break;
        }
    }

    // modal buttons, left to right: [alt] [cancel] [ok]; ids 0 ok, 1 cancel, 2 alt
    mini::vector<int> modal_order() const {
        mini::vector<int> o;
        for (int k = 0; k < (int)modal.picks.size(); k++) o.push_back(Modal::PICK + k);   // [UIT 0570]
        if (!modal.alt.empty()) o.push_back(2);
        if (!modal.cancel.empty()) o.push_back(1);
        if (modal.picks.empty()) o.push_back(0);
        return o;
    }

    void modal_press(int id) {
        if (modal.busy) return;
        mini::function<void()> ok = mini::move(modal.on_ok), alt = mini::move(modal.on_alt), cn = mini::move(modal.on_cancel);   // the modal is cleared next
        mini::function<void()> pk;
        if (id >= Modal::PICK && id < Modal::PICK + (int)modal.picks.size()) pk = mini::move(modal.picks[id - Modal::PICK].fn);
        else if (id >= Modal::PICK) return;
        close_modal();
        if (id == 0 && ok) ok();
        if (id == 1 && cn) cn();
        if (id == 2 && alt) alt();
        if (pk) pk();
    }

    void osk_type(const mini::string &c) {
        if (modal.buf.size() + c.size() <= 260) modal.buf += c;
        modal.error.clear();
        if (modal.shift && c.size() == 1 && isalpha((unsigned char)c[0]) && dev == Device::Gamepad) modal.shift = false;
    }

    void osk_press() {
        if (modal.kr < OSK_SPECIAL_ROW) {
            const char *row = (modal.shift ? kOskRowsShift : kOskRows)[modal.kr];
            osk_type(mini::string(1, row[modal.kc]));
            return;
        }
        switch (modal.kc) {
        case 0: modal.shift = !modal.shift; break;
        case 1: osk_type(" "); break;
        case 2: backspace(); break;
        case 3: modal.buf.clear(); break;
        case 4: paste(); break;
        case 5: edit_done(); break;
        }
    }

    void backspace() {
        if (modal.buf.empty()) return;
        size_t n = modal.buf.size() - 1;
        while (n > 0 && ((unsigned char)modal.buf[n] & 0xC0) == 0x80) n--;
        modal.buf.erase(n);
        modal.error.clear();
    }

    void paste() {
        char *t = SDL_GetClipboardText();
        if (t) {
            mini::string s = t;
            s.erase(mini::remove_if(s.begin(), s.end(), [](char c) { return c == '\r' || c == '\n'; }), s.end());
            osk_type(s);
            SDL_free(t);
        }
    }

    void handle_modal(const Action &a) {
        if (modal.busy) { busy_action(a); return; }   // [UIT 0431] its buttons; the dialog itself stays until the helper ends
        if (modal.kind == Modal::Bind) {       // the presses themselves come in through key_down / pad_button
            if (a.a == A_Back) bind_cancel("Cancelled");
            else if (a.a == A_Reset) bind_clear();
            return;
        }
        if (modal.kind == Modal::Edit) {
            int cols = modal.kr == OSK_SPECIAL_ROW ? 6 : 11;
            switch (a.a) {
            case A_Char: osk_type(a.ch); break;
            case A_Backspace: case A_Reset: backspace(); break;
            case A_Shift: modal.shift = !modal.shift; break;
            case A_Paste: paste(); break;
            case A_Done: case A_Play: edit_done(); break;
            case A_Back: close_modal(); break;
            case A_Accept: if (dev == Device::Gamepad) osk_press(); else edit_done(); break;
            case A_Left: modal.kc = (modal.kc + cols - 1) % cols; break;
            case A_Right: modal.kc = (modal.kc + 1) % cols; break;
            case A_Up:
            case A_Down: {
                int r = (modal.kr + (a.a == A_Down ? 1 : 4)) % 5;
                if (r == OSK_SPECIAL_ROW && modal.kr != OSK_SPECIAL_ROW) modal.kc = mini::min(5, modal.kc * 6 / 11);
                else if (r != OSK_SPECIAL_ROW && modal.kr == OSK_SPECIAL_ROW) modal.kc = mini::min(10, modal.kc * 11 / 6 + 1);
                modal.kr = r;
                break;
            }
            default: break;
            }
            return;
        }
        mini::vector<int> o = modal_order();
        int pos = (int)(mini::find(o.begin(), o.end(), modal.focus) - o.begin());
        switch (a.a) {
        case A_Left: case A_Up: modal.focus = o[mini::max(0, pos - 1)]; break;
        case A_Right: case A_Down: modal.focus = o[mini::min((int)o.size() - 1, pos + 1)]; break;
        case A_Accept: modal_press(modal.focus); break;
        case A_Back: close_modal(); break;
        case A_Grab: case A_Shift: if (!modal.link.empty()) open_link(modal.link); break;   // [UIT 0377] Y / M: the release page
        default: break;
        }
    }
    void open_link(const mini::string &url) {
        SDL_Log("opening %s", url.c_str());
        if (!snap && !SDL_OpenURL(url.c_str())) flash(mini::string("Could not open the browser: ") + SDL_GetError());
    }

    // ---------------------------------------------------------------- drawing: shared pieces
    struct Hit {
        ImVec2 a, b;
        int item = -1;                    // hover focuses this item
        mini::function<void()> click;
        int slider = -1;                  // click/drag sets this setting from x
        float x0 = 0, x1 = 0;
        int col = -1;                     // [UIT 0581] a box of the save editor: hover focuses it
    };
    mini::vector<Hit> hits;
    ImVec2 modal_box_a, modal_box_b;   // [UIT 0466] the dialog drawn in the last frame (checkfit)
    mini::vector<Hit> modal_btns;   // [UIT 0454] this frame's dialog buttons (a left click elsewhere in a key dialog binds the mouse button)
    float mx = -1, my = -1;
    bool follow = true;                   // keep the focused row scrolled into view (off while using the wheel)
    mini::vector<mini::pair<int, mini::string>> script;

    float ease(float cur, float to, float rate) const {
        if (snap) return to;
        float k = 1.0f - mini::exp(-rate * (float)dt);
        float v = cur + (to - cur) * k;
        return mini::fabs(v - to) < 0.25f ? to : v;
    }

    void hit(ImVec2 a, ImVec2 b, int item, mini::function<void()> fn = nullptr) {
        Hit h;
        h.a = a, h.b = b, h.item = item, h.click = mini::move(fn);
        hits.push_back(mini::move(h));
    }

    bool hovered(ImVec2 a, ImVec2 b) const { return mx >= a.x && mx < b.x && my >= a.y && my < b.y; }

    // [UIT 0270] a face button by position (0 bottom, 1 right, 2 left, 3 top), drawn as the connected controller labels
    // it: A B X Y (Xbox and generic), B A Y X (Nintendo), or the PlayStation shapes. Returns the width.
    float face_glyph(float x0, float cy, int pos, bool draw = true, ImU32 fill = 0, ImU32 ink = 0) {
        float rr = d.px(12);
        if (!draw) return rr * 2;
        if (!fill) fill = pal::raised;
        if (!ink) ink = pal::text;
        ImVec2 c = {x0 + rr, cy};
        d.dl->AddCircleFilled(c, rr, fill, 24);
        d.dl->AddCircle(c, rr, alpha(pal::faint, 0.9f), 24, 1);
        if (pad_family == PadFamily::PlayStation) {
            float q = d.px(5.5f), th = d.px(1.6f);
            if (pos == 0) {
                d.dl->AddLine({c.x - q, c.y - q}, {c.x + q, c.y + q}, ink, th);
                d.dl->AddLine({c.x - q, c.y + q}, {c.x + q, c.y - q}, ink, th);
            } else if (pos == 1) d.dl->AddCircle(c, q + d.px(0.5f), ink, 20, th);
            else if (pos == 2) d.dl->AddRect({c.x - q, c.y - q}, {c.x + q, c.y + q}, ink, 0, 0, th);
            else d.dl->AddTriangle({c.x, c.y - q - d.px(1)}, {c.x + q + d.px(0.5f), c.y + q - d.px(1)}, {c.x - q - d.px(0.5f), c.y + q - d.px(1)}, ink, th);
            return rr * 2;
        }
        static const char *kPos[] = {"south", "east", "west", "north"};
        mini::string t = face_name(kPos[pos & 3]);
        ImVec2 ts = d.measure(d.semi, d.fs(13), t);
        d.text(d.semi, d.fs(13), {c.x - ts.x / 2, cy - ts.y / 2}, ink, t);
        return rr * 2;
    }

    // A controller button or a key cap, vertically centred on cy. Returns the width.
    float glyph(Glyph g, float x, float cy, bool draw = true) {
        float h = d.px(24), r = d.px(5), pad = d.px(7), fsz = d.fs(12.5f);
        ImU32 fill = pal::raised, edge = alpha(pal::faint, 0.9f), ink = pal::body;
        auto cap = [&](float x0, const mini::string &t, float minw) {
            float w = mini::max(minw, d.measure(d.semi, fsz, t).x + pad * 2);
            if (draw) {
                d.rect({x0, cy - h / 2}, {x0 + w, cy + h / 2}, fill, r);
                d.outline({x0, cy - h / 2}, {x0 + w, cy + h / 2}, edge, r);
                ImVec2 ts = d.measure(d.semi, fsz, t);
                d.text(d.semi, fsz, {x0 + (w - ts.x) / 2, cy - ts.y / 2}, ink, t);
            }
            return w;
        };
        auto arrows = [&](float x0, bool vertical) {
            float w = d.px(34);
            if (draw) {
                d.rect({x0, cy - h / 2}, {x0 + w, cy + h / 2}, fill, r);
                d.outline({x0, cy - h / 2}, {x0 + w, cy + h / 2}, edge, r);
                float c = x0 + w / 2, sz = d.px(4.5f);
                if (vertical) { d.chevron({c, cy - d.px(4)}, sz, ink, 3); d.chevron({c, cy + d.px(4)}, sz, ink, 1); }
                else { d.chevron({c - d.px(6), cy}, sz, ink, 2); d.chevron({c + d.px(6), cy}, sz, ink, 0); }
            }
            return w;
        };
        auto face = [&](float x0, const char *t) {
            float rr = d.px(12);
            if (draw) {
                d.dl->AddCircleFilled({x0 + rr, cy}, rr, fill, 24);
                d.dl->AddCircle({x0 + rr, cy}, rr, edge, 24, 1);
                ImVec2 ts = d.measure(d.semi, d.fs(13), t);
                d.text(d.semi, d.fs(13), {x0 + rr - ts.x / 2, cy - ts.y / 2}, pal::text, t);
            }
            return rr * 2;
        };
        auto dpad = [&](float x0, bool vertical) {
            float sz = d.px(22), arm = d.px(7.5f), c = x0 + sz / 2;
            if (draw) {
                ImU32 lo = alpha(pal::faint, 0.8f), hi = pal::body;
                d.rect({c - arm / 2, cy - sz / 2}, {c + arm / 2, cy + sz / 2}, vertical ? hi : lo, d.px(2));
                d.rect({c - sz / 2, cy - arm / 2}, {c + sz / 2, cy + arm / 2}, vertical ? lo : hi, d.px(2));
                d.rect({c - arm / 2, cy - arm / 2}, {c + arm / 2, cy + arm / 2}, lo);
            }
            return sz;
        };
        auto menu = [&](float x0) {     // the Start / Menu button
            float w = d.px(30);
            if (draw) {
                d.rect({x0, cy - h / 2}, {x0 + w, cy + h / 2}, fill, h / 2);
                d.outline({x0, cy - h / 2}, {x0 + w, cy + h / 2}, edge, h / 2);
                for (int k = -1; k <= 1; k++)
                    d.rect({x0 + w / 2 - d.px(6), cy + k * d.px(4) - d.px(0.75f)}, {x0 + w / 2 + d.px(6), cy + k * d.px(4) + d.px(0.75f)}, ink);
            }
            return w;
        };
        auto view = [&](float x0) {     // [UIT 0251] the View / Back button: two overlapping windows
            float w = d.px(30);
            if (draw) {
                d.rect({x0, cy - h / 2}, {x0 + w, cy + h / 2}, fill, h / 2);
                d.outline({x0, cy - h / 2}, {x0 + w, cy + h / 2}, edge, h / 2);
                float c = x0 + w / 2, q = d.px(4.5f), o = d.px(2);
                d.outline({c - q - o, cy - q - o}, {c + q - o, cy + q - o}, ink, d.px(1.5f), d.px(1.25f));
                d.rect({c - q + o, cy - q + o}, {c + q + o, cy + q + o}, fill, d.px(1.5f));
                d.outline({c - q + o, cy - q + o}, {c + q + o, cy + q + o}, ink, d.px(1.5f), d.px(1.25f));
            }
            return w;
        };
        float gap = d.px(4);
        bool pad_dev = dev == Device::Gamepad;
        switch (g) {
        case G_Search: return pad_dev ? view(x) : cap(x, "Ctrl F", 0);
        case G_Move: return pad_dev ? dpad(x, true) : arrows(x, true);
        case G_Change: return pad_dev ? dpad(x, false) : arrows(x, false);
        case G_Accept: return pad_dev ? face_glyph(x, cy, confirm_game() ? 1 : 0, draw) : cap(x, "Enter", 0);
        case G_Back: return pad_dev ? face_glyph(x, cy, confirm_game() ? 0 : 1, draw) : cap(x, "Esc", 0);
        case G_Reset: return pad_dev ? face_glyph(x, cy, 2, draw) : cap(x, "Del", 0);
        case G_Shift: return pad_dev ? face_glyph(x, cy, 3, draw) : cap(x, "Shift", 0);
        case G_Grab: return pad_dev ? face_glyph(x, cy, 3, draw) : cap(x, "M", 0);
        case G_Play: return pad_dev ? menu(x) : cap(x, "F5", 0);
        case G_Done: return pad_dev ? menu(x) : cap(x, "Enter", 0);
        case G_Tabs: {
            float w = cap(x, pad_dev ? "LB" : "Q", h);
            return w + gap + cap(x + w + gap, pad_dev ? "RB" : "E", h);
        }
        case G_Page: {
            float w = cap(x, pad_dev ? "LT" : "PgUp", h);
            return w + gap + cap(x + w + gap, pad_dev ? "RT" : "PgDn", h);
        }
        }
        return 0;
    }

    void top_bar(float W) {
        float h = d.px(76), cy = h / 2;
        d.rect({0, 0}, {W, h}, pal::bar);
        d.rect({0, h - 1}, {W, h}, pal::line);
        float x = d.px(40);
        bool pad_dev = dev == Device::Gamepad, live = modal.kind == Modal::None;
        if (logo) {
            float ls = d.px(40);
            d.dl->AddImage((ImTextureID)(intptr_t)logo, {x, cy - ls / 2}, {x + ls, cy + ls / 2});
            x += ls + d.px(14);
        }
        x += name_text(x, cy, d.px(18)) + d.px(34);
        // [UIT 0597] the tabs, the four settings pages as one; the buttons that step through all of them on either side
        struct T { const char *name; int tab; };
        const T ts[] = {{"Play", TAB_PLAY}, {"Settings", last_set}, {"Mods", TAB_MODS}, {"Saves", TAB_SAVES}, {"Extra", TAB_EXTRA}, {"About", TAB_ABOUT}};
        float tfs = d.fs(17), tpad = d.px(15);
        ImVec2 th = d.measure(d.semi, tfs, "Ag");
        auto step = [&](const char *t, int dir) {
            ImVec2 s2 = d.measure(d.semi, d.fs(12.5f), t);
            float w = mini::max(s2.x + d.px(14), d.px(24));
            d.rect({x, cy - d.px(12)}, {x + w, cy + d.px(12)}, pal::raised, d.px(5));
            d.outline({x, cy - d.px(12)}, {x + w, cy + d.px(12)}, alpha(pal::faint, 0.9f), d.px(5));
            d.text(d.semi, d.fs(12.5f), {x + (w - s2.x) / 2, cy - s2.y / 2}, pal::body, t);
            if (live) hit({x, cy - d.px(14)}, {x + w, cy + d.px(14)}, -1, [this, dir] { step_tab(dir); });
            x += w;
        };
        step(pad_dev ? "LB" : "Q", -1);
        x += d.px(8);
        for (auto &t : ts) {
            float w = d.measure(d.semi, tfs, t.name).x + tpad * 2;
            ImVec2 a = {x, 0}, b = {x + w, h};
            bool on = t.tab == tab || (set_page(t.tab) && set_page(tab));
            d.text(d.semi, tfs, {x + tpad, cy - th.y / 2}, on ? pal::text : live && hovered(a, b) ? pal::body : pal::dim, t.name);
            if (t.tab == TAB_ABOUT && (update_avail || !rebuild_line().empty()))   // [UIT 0320] a newer release, [UIT 0389] a rebuild waiting: a small dot after About
                d.dl->AddCircleFilled({x + w - tpad + d.px(7), cy - th.y / 2 + d.px(3)}, d.px(3.5f), pal::gold);
            if (on) {
                float to_x = x + tpad, to_w = w - tpad * 2;
                if (tab_w == 0 || snap) tab_x = to_x, tab_w = to_w;
                tab_x = ease(tab_x, to_x, 16), tab_w = ease(tab_w, to_w, 16);
            }
            if (live) { int tt = t.tab; hit(a, b, -1, [this, tt] { if (!(set_page(tt) && set_page(tab))) switch_tab(tt); }); }
            x += w;
        }
        for (int k = 1; k <= 3; k++) d.rect({tab_x - d.px(2.0f * k), h - d.px(4 + 2.0f * k)}, {tab_x + tab_w + d.px(2.0f * k), h}, alpha(pal::teal, 0.10f), d.px(4));
        d.rect({tab_x, h - d.px(4)}, {tab_x + tab_w, h}, pal::teal, d.px(1));
        x += d.px(8);
        step(pad_dev ? "RB" : "E", 1);

        // right: the running state
        if (running) {
            ImVec2 rs = d.measure(d.reg, d.fs(14), "Game running");
            float rx = W - d.px(40) - rs.x;
            if (rx - d.px(20) > x) {
                d.dl->AddCircleFilled({rx - d.px(10), cy}, d.px(3.5f), pal::teal);
                d.text(d.reg, d.fs(14), {rx, cy - rs.y / 2}, pal::dim, "Game running");
            }
        }
    }

    // [UIT 0597] the column beside the settings list: the four pages, and the parts of the open one (click: goes there)
    void set_rail(float x, float x1, float y, float y1) {
        bool live = modal.kind == Modal::None;
        for (int t : kSetPages) {
            float h = d.px(40);
            ImVec2 a = {x, y}, b = {x1, y + h};
            bool on = t == tab, hov = live && hovered(a, b);
            if (hov && !on) d.rect(a, b, alpha(pal::raised, 0.6f), d.px(6));
            if (on && rail_on() && rail_cur() < 0) d.rect(a, b, pal::focus, d.px(6)), d.ring(a, b);
            ImVec2 ts = d.measure(d.semi, d.fs(17), "Ag");
            d.text(d.semi, d.fs(17), {x + d.px(16), y + (h - ts.y) / 2}, on ? pal::text : hov ? pal::body : pal::dim, kTabNames[t]);
            if (live) hit(a, b, -1, [this, t] { switch_tab(t); });
            y += h + d.px(2);
            if (!on || searching()) continue;
            int cur = rail_cur();
            float left = (float)(3 - (t == TAB_ADVANCED ? 3 : t - 1)) * d.px(42);   // room for the pages still to come
            for (int k = 0; k < (int)items.size(); k++) {
                bool sec = items[k].kind == Item::Group && is_sec(items[k].gid);
                if (items[k].kind != Item::Heading && !sec) continue;
                float sh = d.px(30);
                if (y + sh + left > y1) break;
                ImVec2 sa = {x, y}, sb = {x1, y + sh};
                bool son = k == cur && !sfield, shov = live && hovered(sa, sb);
                if (son) d.rect(sa, sb, pal::focus, d.px(6));
                if (son && rail_on()) d.ring(sa, sb);
                mini::string name = sec ? items[k].gid.substr(items[k].gid.rfind('/') + 1) : items[k].label;
                ImVec2 ss = d.measure(d.reg, d.fs(15), "Ag");
                d.text_fit(son ? d.semi : d.reg, d.fs(15), {x + d.px(30), y + (sh - ss.y) / 2}, son ? pal::text : shov ? pal::body : pal::dim, name, x1 - x - d.px(38));
                if (live) hit(sa, sb, -1, [this, k] {
                    set_sfield(false);
                    focus[tab] = k, follow = true;
                    if (k < (int)items.size() && !items[k].focusable()) move_focus(1, false);
                });
                y += sh;
            }
            y += d.px(8);
        }
    }

    struct Hint { Glyph g; mini::string label; Act act; };

    mini::vector<Hint> hints() {
        mini::vector<Hint> h;
        bool pad_dev = dev == Device::Gamepad;
        if (modal.kind == Modal::Edit) {
            if (pad_dev) {
                h = {{G_Accept, "Type", A_Accept}, {G_Reset, "Delete", A_Backspace}, {G_Shift, "Shift", A_Shift},
                     {G_Done, "Done", A_Done}, {G_Back, "Cancel", A_Back}};
            } else {
                h = {{G_Done, "Save", A_Done}, {G_Back, "Cancel", A_Back}};
            }
            return h;
        }
        if (modal.kind == Modal::Bind) {
            // with the controller dialog every pad button binds; the keyboard cancels and clears
            if (modal.bind_pad && pad_dev) return {};
            return {{G_Reset, "Clear", A_Reset}, {G_Back, "Cancel", A_Back}};
        }
        if (modal.busy) {   // [UIT 0431]
            if (busy_buttons().empty()) return {};
            return {{G_Change, "Choose", A_Right}, {G_Accept, "Select", A_Accept}};
        }
        if (modal.kind != Modal::None && !modal.link.empty())   // [UIT 0377] the update dialog: its release page too
            return {{G_Change, "Choose", A_Right}, {G_Accept, "Select", A_Accept}, {G_Grab, "Release page", A_Grab}, {G_Back, "Cancel", A_Back}};
        if (modal.kind != Modal::None) return {{G_Change, "Choose", A_Right}, {G_Accept, "Select", A_Accept}, {G_Back, "Cancel", A_Back}};
        if (sosk) {   // [UIT 0251] the controller's search keyboard
            if (pad_dev) return {{G_Accept, "Type", A_Accept}, {G_Reset, "Delete", A_Backspace}, {G_Shift, "Space", A_Shift},
                                 {G_Done, "Done", A_Done}, {G_Back, "Close", A_Back}};
            return {{G_Accept, "Done", A_Accept}, {G_Back, "Close", A_Back}};
        }
        if (sfield) {   // the search field
            if (pad_dev) h.push_back({G_Accept, "Keyboard", A_Accept});
            if (smatch > 0 && searching()) h.push_back({pad_dev ? G_Move : G_Accept, "Results", A_Down});
            if (pad_dev && !query[tab].empty()) h.push_back({G_Reset, "Delete", A_Backspace});
            h.push_back({G_Back, query[tab].empty() ? "Leave search" : "Clear", A_Back});
            h.push_back({G_Play, "Play", A_Play});
            return h;
        }
        if (rail_on()) return {{G_Move, "Section", A_Down}, {G_Accept, "Select", A_Accept}, {G_Back, "To Play", A_Back}, {G_Play, "Play", A_Play}};   // [UIT 0598]
        Item *it = items.empty() ? nullptr : &items[focus[tab]];
        if (it && it->kind == Item::Row) {
            const Setting &s = S[it->idx];
            bool on = active(it->idx);
            bool bind = is_bind(it->idx);
            if (picking(it->idx)) {   // [UIT 0598]
                h.push_back({G_Change, "Change", A_Right});
                if (s.type != Type::Choice) h.push_back({G_Grab, "Type a value", A_Grab});
                if (modified(it->idx)) h.push_back({G_Reset, "Default", A_Reset});
                h.push_back({G_Accept, "Done", A_Accept});
                return h;
            }
            if (pad_on() && set_page(tab)) h.push_back({G_Change, "Sections", A_Right});
            if (on && !pad_on() && s.type != Type::Text && !bind) h.push_back({G_Change, "Change", A_Right});
            if (on) h.push_back({G_Accept, bind ? "Bind" : s.type == Type::Bool ? "Toggle" : s.type == Type::Text ? "Edit" : pad_on() ? "Change" : s.type == Type::Choice ? "Next" : "Edit", A_Accept});
            if (modified(it->idx)) h.push_back({G_Reset, "Default", A_Reset});
            h.push_back({G_Back, tab == TAB_PLAY ? "To Play" : searching() ? "To search" : s.groupFolded && expanded.count(gid(s)) ? "Close group" : "Back", A_Back});
        } else if (it && it->kind == Item::Group) {
            h.push_back({G_Accept, expanded.count(it->gid) ? "Close" : "Open", A_Accept});
            int changed = 0;
            group_count(it->gid, &changed);
            if (changed) h.push_back({G_Reset, "Reset group", A_Reset});
            h.push_back({G_Back, "Back", A_Back});
        } else if (it && it->kind == Item::Mod && grab >= 0) {
            h.push_back({G_Move, "Move mod", A_Down});
            h.push_back({G_Accept, "Drop", A_Accept});
        } else if (it && it->kind == Item::Mod) {
            h.push_back({G_Accept, mods.mods[it->idx].enabled ? "Turn off" : "Turn on", A_Accept});
            if (mods.nmods > 1) h.push_back({G_Grab, "Move", A_Grab});
            h.push_back({G_Reset, "Uninstall", A_Reset});
            h.push_back({G_Back, searching() ? "To search" : "Back", A_Back});
        } else if (sv_rows_tab()) {
            sv_hints(h, it);
            return h;
        } else if (it && it->kind == Item::Button && it->idx == B_ResetGroup) {
            h.push_back({G_Accept, "Reset", A_Accept});
            h.push_back({G_Back, "Close group", A_Back});
        } else {
            h.push_back({G_Move, "Move", A_Down});
            h.push_back({G_Accept, "Select", A_Accept});
            if (tab != TAB_PLAY || focus[tab] >= kPlaySide) h.push_back({G_Back, tab == TAB_PLAY ? "To Play" : searching() ? "To search" : "Back", A_Back});
        }
        if (tab != TAB_PLAY && tab != TAB_ABOUT && !pad_dev) h.push_back({G_Page, "Section", A_PageNext});
        if (tab != TAB_PLAY) h.push_back({G_Play, "Play", A_Play});   // [UIT 0598] (the search field and the Play button show their own)
        return h;
    }

    void footer(float W, float H) {
        float h = d.px(58), y = H - h, cy = y + h / 2;
        d.rect({0, y}, {W, H}, pal::bar);
        d.rect({0, y}, {W, y + 1}, pal::line);
        // left: what just happened
        float x = d.px(40);
        float fs = d.fs(14);
        ImVec2 ts = d.measure(d.reg, fs, "Ag");
        mini::string msg, rb;
        ImU32 col = pal::dim;
        bool dot = false;
        if (!save_error.empty()) msg = "Could not save ultrainstincttears.cfg: " + save_error, col = pal::gold;
        else if (now - toast_at < 3.0) msg = toast, col = pal::body, dot = true;
        else if (save_at >= 0) msg = "Saving\xE2\x80\xA6";
        else if (now - saved_at < 2.5) msg = "Saved", dot = true;
        else if (sv_rows_tab()) msg = "";   // [UIT 0475]
        else if (!(rb = rebuild_line()).empty()) msg = rb, col = pal::gold;   // [UIT 0389] click: About > Rebuild the game
        else if (update_avail && !running) msg = avail_line(), col = pal::gold;   // [UIT 0320] the one-line notice
        if (dot) {
            d.check({x + d.px(6), cy}, d.px(9), pal::teal);
            x += d.px(20);
        }
        float hint_w = 0;
        auto hs = hints();
        for (auto &k : hs) hint_w += glyph(k.g, 0, 0, false) + d.px(8) + d.measure(d.reg, fs, k.label).x + d.px(24);
        d.text_fit(d.reg, fs, {x, cy - ts.y / 2}, col, msg, W - hint_w - x - d.px(60));
        if (msg == rb && !rb.empty() && modal.kind == Modal::None)   // [UIT 0389] the notice opens Rebuild the game
            hit({x, y}, {x + mini::min(d.measure(d.reg, fs, msg).x, W - hint_w - x - d.px(60)), H}, -1, [this] { rebuild_start(); });
        // right: what the buttons do here
        float hx = W - d.px(40) - hint_w + d.px(24);
        for (auto &k : hs) {
            float x0 = hx;
            hx += glyph(k.g, hx, cy) + d.px(8);
            float lw = d.measure(d.reg, fs, k.label).x;
            bool hov = hovered({x0, y}, {hx + lw, H});
            d.text(d.reg, fs, {hx, cy - ts.y / 2}, hov ? pal::text : pal::dim, k.label);
            Act act = k.act;
            hit({x0 - d.px(6), y}, {hx + lw + d.px(6), H}, -1, [this, act] {
                if (modal.kind == Modal::None && (act == A_Right || act == A_Down)) return;   // "Change" / "Move" are not buttons
                Action a{act};
                handle(a);
            });
            hx += lw + d.px(24);
        }
    }

    // ---------------------------------------------------------------- drawing: settings tabs
    float ctrl_w() const { return d.px(250); }

    // The value control at the right of a row; [x0, x1] is its box, cy its centre line.
    void control(int i, float x0, float x1, float cy, bool foc, float fade, bool live) {
        if (locked(i)) live = false;   // [UIT 0070] greyed out: no click targets
        const Setting &s = S[i];
        Value v = val(i);
        auto A = [&](ImU32 c) { return alpha(c, fade); };
        float fs = d.fs(16);
        ImVec2 ts = d.measure(d.semi, fs, "Ag");
        if (foc && picking(i)) {   // [UIT 0598] being changed
            ImVec2 a = {x0 - d.px(8), cy - d.px(21)}, b = {x1 + d.px(8), cy + d.px(21)};
            d.rect(a, b, pal::bg, d.px(6)), d.outline(a, b, pal::gold, d.px(6), d.px(2));
        }
        switch (s.type) {
        case Type::Bool: {
            float tw = d.px(46), th = d.px(24);
            ImVec2 a = {x1 - tw, cy - th / 2}, b = {x1, cy + th / 2};
            float &k = knob[i];
            float to = v.b ? 1.0f : 0.0f;
            if (!knob.count(-1 - i) || snap) k = to, knob[-1 - i] = 1;
            k = ease(k * 100, to * 100, 18) / 100;
            d.toggle(a, b, k, fade);
            mini::string lbl = v.b ? "On" : "Off";
            ImVec2 ls = d.measure(d.semi, fs, lbl);
            d.text(d.semi, fs, {a.x - d.px(14) - ls.x, cy - ts.y / 2}, A(v.b ? pal::text : pal::dim), lbl);
            if (live) hit({a.x - d.px(14) - ls.x - d.px(6), cy - d.px(20)}, {x1 + d.px(4), cy + d.px(20)}, -1, [this, i] {
                Value nv = val(i);
                nv.b = !nv.b;
                set(i, nv);
            });
            break;
        }
        case Type::Choice: {
            mini::string lbl = display(s, v);
            float cw = x1 - x0;
            int n = (int)s.choices.size();
            bool custom = v.kind == Value::Custom;
            bool can_l = live && (custom || v.index > 0), can_r = live && (custom || v.index < n - 1);
            if (s.key == "TOTK_UPSCALER" && !dll && !custom && v.index == n - 2) can_r = false;
            float ch = d.px(6);
            ImU32 on = foc && (!pad_on() || picking(i)) ? pal::gold : pal::body;
            d.chevron({x0 + d.px(10), cy - d.px(4)}, ch, A(can_l ? on : alpha(pal::faint, 0.5f)), 2);
            d.chevron({x1 - d.px(10), cy - d.px(4)}, ch, A(can_r ? on : alpha(pal::faint, 0.5f)), 0);
            ImVec2 ls = d.measure(d.semi, fs, lbl);
            float maxw = cw - d.px(48);
            float lx = x0 + (cw - mini::min(ls.x, maxw)) / 2;
            d.text_fit(d.semi, fs, {lx, cy - d.px(4) - ts.y / 2}, A(foc ? pal::text : pal::body), lbl, maxw);
            if (n <= 12) {            // position pips under the label
                float pw = d.px(5), pg = d.px(5);
                float total = n * pw + (n - 1) * pg, px0 = x0 + (cw - total) / 2, py = cy + d.px(13);
                for (int c = 0; c < n; c++) {
                    bool cur = !custom && c == v.index;
                    bool ok = choice_ok(i, c);
                    ImU32 pc = cur ? (foc ? pal::teal : pal::body) : alpha(pal::faint, ok ? 0.8f : 0.3f);
                    d.rect({px0 + c * (pw + pg), py - d.px(1.5f)}, {px0 + c * (pw + pg) + pw, py + d.px(1.5f)}, A(pc), d.px(1.5f));
                }
            }
            if (live) {
                hit({x0 - d.px(4), cy - d.px(22)}, {x0 + d.px(28), cy + d.px(22)}, -1, [this, i] { step(i, -1, 0, false); });
                hit({x1 - d.px(28), cy - d.px(22)}, {x1 + d.px(4), cy + d.px(22)}, -1, [this, i] { step(i, 1, 0, false); });
            }
            break;
        }
        case Type::Int:
        case Type::Float: {
            mini::string lbl = display(s, v);
            ImVec2 ls = d.measure(d.semi, fs, lbl);
            d.text_fit(d.semi, fs, {x1 - mini::min(ls.x, x1 - x0), cy - d.px(7) - ts.y / 2}, A(foc ? pal::text : pal::body), lbl, x1 - x0, false);
            float ty = cy + d.px(13), tx0 = x0 + d.px(40), tx1 = x1;
            d.rect({tx0, ty - d.px(1.5f)}, {tx1, ty + d.px(1.5f)}, A(pal::line), d.px(1.5f));
            auto pos = [&](double n) { return tx0 + (float)((n - s.min) / (s.max - s.min)) * (tx1 - tx0); };
            Value dv = default_value(s);
            if (dv.kind == Value::Normal) d.rect({pos(dv.num) - d.px(0.75f), ty - d.px(5)}, {pos(dv.num) + d.px(0.75f), ty + d.px(5)}, A(pal::faint));
            if (v.kind == Value::Normal) {
                float p = pos(mini::clamp(v.num, s.min, s.max));
                d.rect({tx0, ty - d.px(1.5f)}, {p, ty + d.px(1.5f)}, A(foc ? pal::teal : pal::dim), d.px(1.5f));
                d.dl->AddCircleFilled({p, ty}, d.px(foc ? 7 : 6), A(foc ? pal::gold : pal::body), 20);
            }
            if (live) {
                Hit h;
                h.a = {tx0 - d.px(8), ty - d.px(12)}, h.b = {tx1 + d.px(8), ty + d.px(12)};
                h.slider = i, h.x0 = tx0, h.x1 = tx1;
                hits.push_back(h);
                hit({x0, cy - d.px(24)}, {x1, ty - d.px(12)}, -1, [this, i] { edit(i); });
            }
            break;
        }
        case Type::Text: {
            mini::string lbl = display(s, v);
            ImVec2 ls = d.measure(d.reg, fs, lbl);
            float w = mini::min(ls.x, x1 - x0);
            d.text_fit(d.reg, fs, {x1 - w, cy - ts.y / 2}, A(v.kind == Value::Auto ? pal::dim : foc ? pal::text : pal::body), lbl, x1 - x0, true);
            if (live) hit({x0, cy - d.px(24)}, {x1, cy + d.px(24)}, -1, [this, i] { edit(i); });
            break;
        }
        case Type::Pad:
        case Type::Key: {
            // key caps, right aligned: what this Switch button is on now
            bool pad = s.type == Type::Pad;
            mini::vector<mini::string> l = bind_list(v.text, pad);
            float cfs = d.fs(14.5f), chh = d.px(28), gap = d.px(6);
            float x = x1, ccy = cy;
            if (l.empty()) {
                ImVec2 ls = d.measure(d.reg, fs, "Not bound");
                d.text(d.reg, fs, {x1 - ls.x, ccy - ls.y / 2}, A(pal::gold), "Not bound");
            }
            for (int k = (int)l.size() - 1; k >= 0; k--) {
                mini::string lbl = bind_label(pad, l[k]);
                ImVec2 ls = d.measure(d.semi, cfs, lbl);
                float cw = mini::max(chh, ls.x + d.px(20));
                if (x - cw < x0 && k < (int)l.size() - 1) break;
                ImVec2 a = {x - cw, ccy - chh / 2}, b = {x, ccy + chh / 2};
                d.rect(a, b, A(foc ? pal::raised : pal::bg), pad ? chh / 2 : d.px(6));
                d.outline(a, b, A(foc ? pal::ring : pal::line), pad ? chh / 2 : d.px(6), d.px(1.25f));
                d.text_fit(d.semi, cfs, {a.x + (cw - mini::min(ls.x, cw - d.px(12))) / 2, ccy - ls.y / 2}, A(foc ? pal::text : pal::body), lbl, cw - d.px(12));
                x -= cw + gap;
                if (k > 0) {
                    ImVec2 os = d.measure(d.reg, d.fs(13), "or");
                    if (x - os.x - gap < x0) break;
                    d.text(d.reg, d.fs(13), {x - os.x, ccy - os.y / 2}, A(pal::faint), "or");
                    x -= os.x + gap;
                }
            }
            if (live) hit({x0, cy - d.px(24)}, {x1, cy + d.px(24)}, -1, [this, i] { open_bind(i); });
            break;
        }
        }
    }

    void slider_set(const Hit &h, float x) {
        const Setting &s = S[h.slider];
        double t = mini::clamp((x - h.x0) / (h.x1 - h.x0), 0.0f, 1.0f);
        double v = s.min + t * (s.max - s.min);
        v = s.min + mini::round((v - s.min) / s.step) * s.step;
        v = mini::clamp(v, s.min, s.max);
        Value cur = val(h.slider);
        if (cur.kind == Value::Normal && cur.num == v) return;
        Value nv;
        nv.num = v;
        set(h.slider, nv);
    }
    Hit drag_hit;

    void mod_button(int b, mini::string *title, mini::string *meta, ImU32 *mc) const {   // 0059: Mods tab buttons
        int on = 0;
        for (int k = 0; k < mods.nmods; k++) on += mods.mods[k].enabled;
        switch (b) {
        case B_ModFile: *title = "Install from a file\xE2\x80\xA6"; *meta = ".zip, .7z, .rar or a game file; or drop it here"; break;
        case B_ModFolder: *title = "Install a mod folder\xE2\x80\xA6"; *meta = "Copied, the original stays"; break;
        case B_ModInbox:
            *title = "Install from mods-inbox";
            *meta = inbox.empty() ? mini::string("Empty") : plural((long long)inbox.size(), "waiting", "waiting");
            if (!inbox.empty()) *mc = pal::teal;
            break;
        case B_ModAllOn: *title = "Turn all mods on"; *meta = num(on) + " of " + num(mods.nmods) + " on"; break;
        case B_ModAllOff:   // [UIT 0062] Disable Mods / Enable Mods
            if (int ch = (int)cheats_on_now().size(); on || ch) {   // [UIT 0175] the cheats count too
                *title = "Disable Mods";
                *meta = mods.nmods ? num(on) + " of " + num(mods.nmods) + " on" : mini::string();
                if (ch) *meta += (meta->empty() ? "" : " \xC2\xB7 ") + plural(ch, "cheat", "cheats") + " on";
            } else {
                int back = (int)mods_before_disable().size(), cback = (int)cheats_before_disable().size();
                bool all = mods.nmods && (mods_before_has_mods() || !cback);
                *title = "Enable Mods";
                *meta = "All off now \xC2\xB7 turns " + (back ? "the " + num(back) + " from before" : all ? "all " + num(mods.nmods) : mini::string()) +
                        (cback ? mini::string(back || all ? " and " : "") + "the " + plural(cback, "cheat", "cheats") : mini::string()) + " back on";
                *mc = pal::teal;
            }
            break;
        case B_ModOpen: *title = "Open the mods folder"; *meta = mods_dir(); *mc = pal::faint; break;
        default: break;
        }
    }

    void settings_tab(float W, float H) {
        float top = d.px(76), bottom = H - d.px(58);
        float lx0 = d.px(64), lx1 = x_list_right(W);
        if (set_page(tab)) { set_rail(d.px(40), d.px(236), top + d.px(34), bottom - d.px(16)); lx0 = d.px(284); }   // [UIT 0597]
        bool live = modal.kind == Modal::None;
        // heading
        float y = top + d.px(34), ty = y;
        bool ex = tab == TAB_EXTRA;   // [UIT 0587] its three pages
        bool so = sv_is_open();   // [UIT 0581] an open save: its name, the save button and the strip of sections
        mini::string title = so ? sv_slot_name() : mini::string(kTabNames[tab]);
        if (so || ex) y = ty = top + d.px(20);
        ImVec2 tsz = d.measure(d.semi, d.fs(30), title);
        y += d.text(d.semi, d.fs(30), {lx0, y}, pal::text, title) + d.px(4);
        // [UIT 0251] the search field, on the title's line at the right of the list. [UIT 0300] centred on the title
        // row, and its width (+ a gap) is kept free on the right of the title and of the description below it: the
        // description wraps in what is left (more lines on a narrow window; the list then starts lower)
        float fh = d.px(40), gap = d.px(24);
        float fx0 = mini::max(lx0 + tsz.x + d.px(28), lx1 - d.px(ex ? 260 : 340)), fy0 = mini::floor(ty + tsz.y / 2 - fh / 2);
        search_field({fx0, fy0}, {lx1, fy0 + fh});
        float hx1 = mini::max(lx0 + d.px(120), fx0 - gap), hy1 = y;
        if (searching()) { search_status(lx0, y, hx1); hy1 = y + d.measure(d.semi, d.fs(15.5f), "Ag").y; }
        else if (mini::string bl = tab_blurb(); !bl.empty()) hy1 = y + d.text(d.reg, d.fs(15.5f), {lx0, y}, pal::dim, bl, hx1 - lx0);
        hy1 = mini::max(hy1, fy0 + fh);
        float ly0 = mini::max(top + d.px(100), mini::floor(hy1 + d.px(22))), ly1 = bottom - d.px(16);
        float ptop = top + d.px(34);   // the panel on the right
        if (so) {
            if (!(sv.page == SP_Cat && sv_stage() && !sv.pouch[save::C_ARMOR].items.empty() && !sfield && !sosk)) sv_save_button(W - d.px(56), mini::floor(ty + tsz.y / 2), live);
            ptop = sv_strip(lx0, W - d.px(56), hy1 + d.px(14), live) + d.px(18);
            ly0 = ptop - d.px(4);
        }
        if (ex) ptop = x_strip(lx0, W - d.px(56), hy1 + d.px(14), live) + d.px(18), ly0 = ptop - d.px(4);
        float vh = ly1 - ly0;

        // positions
        mini::vector<float> ys(items.size());
        float total = 0;
        for (size_t k = 0; k < items.size(); k++) {
            if (items[k].kind == Item::Heading && k > 0) total += d.px(14);
            if (items[k].kind == Item::Group && is_sec(items[k].gid) && k > 0) total += d.px(40);   // [UIT 0540] room for the divider
            else if (items[k].kind == Item::Group && k > 0 && items[k - 1].kind != Item::Group) total += d.px(14);
            ys[k] = total;
            total += d.px(items[k].h) + (items[k].kind == Item::Group ? d.px(8) : 0);
        }
        total += d.px(24);
        int f = focus[tab];
        float &sc = scroll[tab], &st = scroll_to[tab];
        float maxs = mini::max(0.0f, total - vh);
        if (follow && sfield) st = 0;   // [UIT 0251] the field: the results from the top
        else if (follow && !items.empty()) {
            float fy0 = ys[f], fy1 = ys[f] + d.px(items[f].h), margin = d.px(96);
            // a heading right above the focus scrolls in with it
            if (f > 0 && items[f - 1].kind == Item::Heading) fy0 = ys[f - 1];
            if (rail_on()) st = fy0;   // [UIT 0598] the part chosen on the left starts at the top
            else if (fy0 - margin < st) st = fy0 - margin;
            if (!rail_on() && fy1 + margin > st + vh) st = fy1 + margin - vh;
        }
        st = mini::clamp(st, 0.0f, maxs);
        sc = ease(sc, st, 14);
        sc = mini::clamp(sc, 0.0f, maxs);

        d.dl->PushClipRect({lx0 - d.px(24), ly0}, {lx1 + d.px(8), ly1}, true);
        float rx0 = lx0 - d.px(16), rx1 = lx1;
        // focus highlight eases between rows
        if (!items.empty()) {
            ImVec4 to = sv_focus_rect(items[f], rx0, rx1, ly0 + ys[f] - sc, ly0 + ys[f] - sc + d.px(items[f].h));
            if (!frect_valid || snap) frect = to, frect_valid = true;
            frect.x = ease(frect.x, to.x, 22), frect.y = ease(frect.y, to.y, 22);
            frect.z = ease(frect.z, to.z, 22), frect.w = ease(frect.w, to.w, 22);
        }
        float cx1 = rx1 - d.px(20), cx0 = cx1 - ctrl_w();
        for (size_t k = 0; k < items.size(); k++) {
            Item &it = items[k];
            float y0 = ly0 + ys[k] - sc, h = d.px(it.h), y1 = y0 + h;
            if (y1 < ly0 - d.px(40) || y0 > ly1 + d.px(40)) continue;
            bool foc = (int)k == f && !sfield && !rail_on();   // [UIT 0251] the search field has the focus instead
            if (it.kind == Item::Heading) {
                ImVec2 ts = d.measure(d.semi, d.fs(12.5f), "A");
                ts = d.measure(d.semi, d.fs(15), "A");
                d.text(d.semi, d.fs(16), {lx0 - d.px(2), y1 - d.px(12) - ts.y}, pal::teal, it.label);
                continue;
            }
            if (it.kind == Item::Group && is_sec(it.gid)) {   // [UIT 0540] a folded section: set apart from the groups above
                bool open = expanded.count(it.gid) > 0;
                ImVec2 a = {rx0, y0}, b = {rx1, y1};
                if (k > 0) d.rect({rx0, y0 - d.px(21)}, {rx1, y0 - d.px(20)}, pal::line);   // a divider across the list
                if (open) {   // a rail beside what the section holds, down to the next section (or the end of the list)
                    size_t e = k + 1;
                    while (e < items.size() && !(items[e].kind == Item::Group && is_sec(items[e].gid))) e++;
                    float ry1 = ly0 + ys[e - 1] - sc + d.px(items[e - 1].h);
                    if (e > k + 1) d.rect({rx0 - d.px(7), y1 + d.px(6)}, {rx0 - d.px(5), ry1}, pal::line, d.px(1));
                }
                d.rect(a, b, foc ? pal::focus : pal::raised, d.px(10));
                d.outline(a, b, foc ? alpha(pal::teal, 0.55f) : pal::line, d.px(10), d.px(1));
                if (foc) d.ring(a, b);
                float cy = (y0 + y1) / 2;
                d.chevron({lx0 + d.px(6), cy}, d.px(6), foc ? pal::teal : pal::dim, open ? 1 : 0);
                mini::string name = it.gid.substr(it.gid.rfind('/') + 1), sub;
                size_t colon = it.label.find(": ");
                if (colon != mini::string::npos) {
                    sub = it.label.substr(colon + 2);
                    if (!sub.empty() && sub[0] >= 'a' && sub[0] <= 'z') sub[0] = (char)(sub[0] - 32);
                }
                ImVec2 ts = d.measure(d.semi, d.fs(18.5f), "Ag"), ss = d.measure(d.reg, d.fs(14), "Ag");
                float tx = lx0 + d.px(28), ty = cy - (ts.y + d.px(4) + ss.y) / 2;
                d.text(d.semi, d.fs(18.5f), {tx, ty}, foc ? pal::text : pal::body, name);
                float bx = tx + d.measure(d.semi, d.fs(18.5f), name).x + d.px(12);
                badge(bx, ty + (ts.y - d.px(24)) / 2, name == "Developer tools" ? "For bug reports" : "Advanced users",
                      pal::dim, alpha(pal::line, 0.9f));
                int changed = 0, n = group_count(it.gid, &changed);
                mini::string meta = mini::to_string(n) + (n == 1 ? " setting" : " settings");
                if (changed) meta += " \xC2\xB7 " + mini::to_string(changed) + " changed";
                ImVec2 ms = d.measure(d.reg, d.fs(14), meta);
                d.text(d.reg, d.fs(14), {cx1 - ms.x, cy - ms.y / 2}, changed ? pal::teal : pal::dim, meta);
                if (!sub.empty()) d.text_fit(d.reg, d.fs(14), {tx, ty + ts.y + d.px(4)}, pal::dim, sub, cx1 - ms.x - d.px(24) - tx);
                if (live) {
                    mini::string g = it.gid;
                    int kk = (int)k;
                    hit(a, b, kk, [this, g, kk] { focus[tab] = kk; toggle_group(g); });
                }
                continue;
            }
            if (it.kind == Item::Group) {
                bool open = expanded.count(it.gid) > 0;
                ImVec2 a = {rx0, y0}, b = {rx1, y1};
                d.rect(a, b, foc ? pal::focus : pal::panel, d.px(8));
                if (foc) d.ring(a, b);
                float cy = (y0 + y1) / 2;
                d.chevron({lx0 + d.px(6), cy}, d.px(5.5f), foc ? pal::teal : pal::dim, open ? 1 : 0);
                ImVec2 ts = d.measure(d.semi, d.fs(17), "Ag");
                d.text(d.semi, d.fs(17), {lx0 + d.px(26), cy - ts.y / 2}, foc ? pal::text : pal::body, it.label);
                int changed = 0, n = group_count(it.gid, &changed);
                mini::string meta = mini::to_string(n) + (n == 1 ? " setting" : " settings");
                if (changed) meta += " \xC2\xB7 " + mini::to_string(changed) + " changed";
                ImVec2 ms = d.measure(d.reg, d.fs(14), meta);
                d.text(d.reg, d.fs(14), {cx1 - ms.x, cy - ms.y / 2}, changed ? pal::teal : pal::dim, meta);
                if (live) {
                    mini::string g = it.gid;
                    int kk = (int)k;
                    hit(a, b, kk, [this, g, kk] { focus[tab] = kk; toggle_group(g); });
                }
                continue;
            }
            if (it.kind == Item::Note && it.idx >= 5) {   // [UIT 0475] the Saves tab: a note (5), a warning (6), nothing matched (7)
                if (it.idx == 7) {
                    d.text_fit(d.semi, d.fs(17.5f), {lx0 + d.px(6), y0 + d.px(10)}, pal::body, "Nothing here matches \xE2\x80\x9C" + query[tab] + "\xE2\x80\x9D", rx1 - lx0 - d.px(36));
                    d.text(d.reg, d.fs(14.5f), {lx0 + d.px(6), y0 + d.px(38)}, pal::dim, "Try fewer words or part of a name.", rx1 - lx0 - d.px(36));
                    continue;
                }
                if (it.idx == 6) d.dl->AddCircleFilled({lx0 + d.px(6), y0 + d.px(18)}, d.px(3.5f), pal::gold, 12);
                d.text(d.reg, d.fs(15), {lx0 + d.px(it.idx == 6 ? 22 : 6), y0 + d.px(it.idx == 6 ? 8 : 12)}, it.idx == 6 ? pal::gold : pal::dim, it.label, rx1 - lx0 - d.px(36));
                continue;
            }
            if (it.kind == Item::Sv) { sv_draw(it, (int)k, foc, live, lx0, rx0, rx1, cx0, cx1, y0, y1, ly0, ly1); continue; }
            if (it.kind == Item::Note && it.idx == 2) {   // [UIT 0251] the search found nothing on this tab
                bool other = false;
                for (int t = 1; t < TAB_ABOUT; t++) other |= sother[t] > 0;
                d.text_fit(d.semi, d.fs(17.5f), {lx0 + d.px(6), y0 + d.px(10)}, pal::body,
                           "No settings match \xE2\x80\x9C" + query[tab] + "\xE2\x80\x9D", rx1 - lx0 - d.px(36));
                d.text(d.reg, d.fs(14.5f), {lx0 + d.px(6), y0 + d.px(38)}, pal::dim,
                       other ? mini::string("Other tabs have some:") : mini::string("Try fewer words or part of a word. Names, descriptions and cfg keys (TOTK_\xE2\x80\xA6) are searched."),
                       rx1 - lx0 - d.px(36));
                continue;
            }
            if (it.kind == Item::Note) {          // 0059: Mods tab notes (no mods yet; Load mods is off)
                float cy = (y0 + y1) / 2;
                mini::string t = it.idx == 1 ? mini::string("Load mods is off (Mod settings, below): the game starts with its own files. The list still saves.")
                                             : "No mods yet. Install one above, drop a .zip, .7z, .rar or mod folder on this window, or put mod "
                                               "folders (with their romfs folder) in " + mods_dir();
                ImU32 c = it.idx == 1 ? pal::gold : pal::dim;
                if (it.idx == 1) d.dl->AddCircleFilled({lx0 + d.px(6), y0 + d.px(18)}, d.px(3.5f), pal::gold, 12);
                d.text(d.reg, d.fs(15), {lx0 + d.px(it.idx == 1 ? 22 : 6), y0 + d.px(it.idx == 1 ? 8 : 12)}, c, t, rx1 - lx0 - d.px(36));
                continue;
            }
            if (it.kind == Item::Mod) {           // 0059: one mod: priority, name, what it changes, the on/off switch
                int mk = it.idx;
                const ModfsMod &m = mods.mods[mk];
                bool en = m.enabled, grabbed = grab == mk;
                float fade = en ? 1.0f : 0.5f;
                ImVec2 a = {rx0, y0}, b = {rx1, y1};
                bool hov = live && hovered(a, b);
                if (foc) {
                    ImVec2 fa = {frect.x, frect.y}, fb = {frect.x + frect.z, frect.y + frect.w};
                    d.rect(fa, fb, pal::focus, d.px(8));
                    d.ring(fa, fb);
                }
                if (grabbed) d.outline({a.x + 1, a.y + 1}, {b.x - 1, b.y - 1}, pal::teal, d.px(8), d.px(2));
                if (live) { int kk = (int)k; hit({rx0, mini::max(y0, ly0)}, {rx1, mini::min(y1, ly1)}, kk, [this, kk] { focus[tab] = kk; }); }
                float cy = (y0 + y1) / 2;
                mini::string pos = num(mk + 1);
                ImVec2 ps = d.measure(d.semi, d.fs(15), pos);
                d.text(d.semi, d.fs(15), {lx0 + d.px(16) - ps.x / 2, cy - ps.y / 2}, grabbed ? pal::teal : pal::faint, pos);
                float tx = lx0 + d.px(38);
                // the switch
                float tw = d.px(46), th = d.px(24);
                ImVec2 sa = {cx1 - tw, cy - th / 2}, sb = {cx1, cy + th / 2};
                float &kn = knob[1000000 + mk];
                float to = en ? 1.0f : 0.0f;
                if (!knob.count(-1000001 - mk) || snap) kn = to, knob[-1000001 - mk] = 1;
                kn = ease(kn * 100, to * 100, 18) / 100;
                d.toggle(sa, sb, kn);
                if (live) hit({sa.x - d.px(8), cy - d.px(20)}, {sb.x + d.px(4), cy + d.px(20)}, -1, [this, mk] { mod_set(mk, !mods.mods[mk].enabled); });
                float right = sa.x - d.px(16);
                // move arrows (mouse): on the row under the mouse or the focused one
                if (live && dev == Device::Keyboard && (hov || foc) && mods.nmods > 1) {
                    for (int dir_ = 1; dir_ >= -1; dir_ -= 2) {   // placed right to left: reads up, down
                        bool can = dir_ < 0 ? mk > 0 : mk < mods.nmods - 1;
                        ImVec2 c = {right - d.px(14), cy};
                        ImVec2 ha = {c.x - d.px(14), c.y - d.px(16)}, hb = {c.x + d.px(14), c.y + d.px(16)};
                        bool hv = can && hovered(ha, hb);
                        if (hv) d.rect(ha, hb, pal::raised, d.px(6));
                        d.chevron(c, d.px(5.5f), !can ? alpha(pal::faint, 0.4f) : hv ? pal::teal : pal::dim, dir_ < 0 ? 3 : 1);
                        if (can) hit(ha, hb, -1, [this, mk, dir_] { mod_move(mk, dir_); });
                        right -= d.px(32);
                    }
                    right -= d.px(6);
                }
                // name, version
                float nameY = y0 + d.px(14), tw2 = right - tx - d.px(8);
                mini::string title = mod_title(mk);
                ImVec2 ns = d.measure(d.semi, d.fs(17.5f), title);
                search_marks(d.semi, d.fs(17.5f), {tx, nameY}, title, tw2);
                d.text_fit(d.semi, d.fs(17.5f), {tx, nameY}, alpha(foc ? pal::text : pal::body, fade), title, tw2);
                if (m.version[0] && ns.x + d.px(90) < tw2)
                    d.text_fit(d.reg, d.fs(14), {tx + ns.x + d.px(10), nameY + d.px(3)}, pal::faint, m.version, tw2 - ns.x - d.px(10));
                // what it does, the most important thing first
                mini::string sub;
                ImU32 sc2 = pal::dim;
                unsigned code = m.unsupported & (MODFS_CODE | MODFS_U_CHEATS | MODFS_U_FPSRES | MODFS_U_DLL);
                bool patches = (m.patches & MODFS_PATCHES) != 0;   // [UIT 0479] built in at the rebuild
                if (grabbed) sub = "Moving: up / down, then drop it", sc2 = pal::teal;
                else if (m.unsupported & MODFS_U_EMPTY) sub = code ? "Code patches only: nothing here can load" : "No game files in it: nothing to load", sc2 = pal::gold;
                else if (!m.nfiles && patches) sub = mini::string(en ? "" : "Off \xC2\xB7 ") + "Code patches: built into the game at the next rebuild";
                else {
                    sub = plural(m.nfiles, "file", "files") + " \xC2\xB7 " + fmt_bytes(m.bytes);
                    if (!en) sub = "Off \xC2\xB7 " + sub;
                    else {
                        if (m.nlost) sub += " \xC2\xB7 " + num(m.nlost) + " replaced by a higher mod";
                        else if (m.nwon) sub += " \xC2\xB7 wins " + num(m.nwon) + " over lower mods";
                    }
                    if (code) sub += " \xC2\xB7 some of its code cannot load", sc2 = pal::gold;
                    else if (patches) sub += " \xC2\xB7 code patches built in at the rebuild";
                }
                if (!en && !grabbed && sc2 == pal::dim) sc2 = pal::faint;
                d.text_fit(d.reg, d.fs(14.5f), {tx, nameY + d.px(26)}, sc2, sub, tw2);
                continue;
            }
            if (it.kind == Item::Button && it.idx != B_ResetGroup) {   // 0059: the Mods tab's actions
                ImVec2 a = {rx0 + d.px(6), y0 + d.px(8)}, b = {rx1, y1 - d.px(8)};
                bool hov = live && hovered(a, b);
                d.rect(a, b, foc ? pal::focus : hov ? mix(pal::bg, pal::focus, 0.5f) : pal::bg, d.px(8));
                d.outline(a, b, foc ? pal::ring : pal::line, d.px(8), d.px(1.25f));
                float cy = (y0 + y1) / 2;
                mini::string title, meta;
                ImU32 mc = pal::dim;
                if (it.idx == B_SearchIn) title = it.label, meta = "The same words there";
                else mod_button(it.idx, &title, &meta, &mc);
                ImVec2 ic = {lx0 + d.px(12), cy};
                ImU32 icol = foc ? pal::teal : pal::body;
                if (it.idx == B_ModFile || it.idx == B_ModFolder || it.idx == B_ModInbox) {
                    d.rect({ic.x - d.px(6), ic.y - d.px(1)}, {ic.x + d.px(6), ic.y + d.px(1)}, icol);
                    d.rect({ic.x - d.px(1), ic.y - d.px(6)}, {ic.x + d.px(1), ic.y + d.px(6)}, icol);
                } else if (it.idx == B_ModAllOn) d.check(ic, d.px(9), icol);
                else if (it.idx == B_ModAllOff) { if (mods_any_on()) d.cross(ic, d.px(7), icol); else d.check(ic, d.px(9), icol); }
                else d.chevron(ic, d.px(5), icol, 0);
                ImVec2 ts = d.measure(d.semi, d.fs(16), "Ag");
                float tx = lx0 + d.px(32);
                d.text(d.semi, d.fs(16), {tx, cy - ts.y / 2}, foc ? pal::text : pal::body, title);
                float tw = d.measure(d.semi, d.fs(16), title).x;
                float mw = mini::max(0.0f, cx1 - (tx + tw + d.px(24)));
                ImVec2 ms = d.measure(d.reg, d.fs(14), meta);
                float w2 = mini::min(ms.x, mw);
                d.text_fit(d.reg, d.fs(14), {cx1 - w2, cy - ms.y / 2}, mc, meta, w2, true);
                if (live) {
                    int kk = (int)k, bb = it.idx, tt = atoi(it.gid.c_str());
                    hit(a, b, kk, [this, kk, bb, tt] { focus[tab] = kk; if (bb == B_SearchIn) search_go(tt); else press_button(bb); });
                }
                continue;
            }
            if (it.kind == Item::Button) {        // "Reset all to defaults" at the end of a binding group
                int changed = 0;
                group_count(it.gid, &changed);
                ImVec2 a = {rx0 + d.px(6), y0 + d.px(8)}, b = {rx1, y1 - d.px(8)};
                bool hov = live && hovered(a, b);
                d.rect(a, b, foc ? pal::focus : hov ? mix(pal::bg, pal::focus, 0.5f) : pal::bg, d.px(8));
                d.outline(a, b, foc ? pal::ring : pal::line, d.px(8), d.px(1.25f));
                float cy = (y0 + y1) / 2;
                d.reset_icon({lx0 + d.px(12), cy}, d.px(6.5f), changed ? (foc ? pal::teal : pal::body) : pal::faint);
                ImVec2 ts = d.measure(d.semi, d.fs(16), "Ag");
                d.text(d.semi, d.fs(16), {lx0 + d.px(32), cy - ts.y / 2}, changed ? (foc ? pal::text : pal::body) : pal::dim,
                       "Reset " + lc_first(group_label(it.gid)) + " to defaults");
                mini::string meta = changed ? mini::to_string(changed) + " changed" : mini::string("All at the defaults");
                ImVec2 ms = d.measure(d.reg, d.fs(14), meta);
                d.text(d.reg, d.fs(14), {cx1 - ms.x, cy - ms.y / 2}, changed ? pal::teal : pal::faint, meta);
                if (live) {
                    mini::string g = it.gid;
                    int kk = (int)k;
                    hit(a, b, kk, [this, g, kk] { focus[tab] = kk; reset_group(g); });
                }
                continue;
            }
            // a setting row
            int i = it.idx;
            const Setting &s = S[i];
            bool on = active(i);
            float fade = on ? 1.0f : 0.45f;
            if (foc) {
                ImVec2 a = {frect.x, frect.y}, b = {frect.x + frect.z, frect.y + frect.w};
                d.rect(a, b, pal::focus, d.px(8));
                d.ring(a, b);
            }
            if (live) {
                int kk = (int)k;
                hit({rx0, mini::max(y0, ly0)}, {rx1, mini::min(y1, ly1)}, kk, [this, kk, i] {
                    focus[tab] = kk;
                    if (S[i].type == Type::Bool && active(i)) { Value v = val(i); v.b = !v.b; set(i, v); }
                    if (is_bind(i) && active(i)) open_bind(i);
                });
            }
            float tx = lx0 + d.px(6);
            float nameY = y0 + d.px(15);
            bool mod = modified(i);
            if (mod) d.dl->AddCircleFilled({lx0 - d.px(6), nameY + d.px(10)}, d.px(3), pal::teal, 12);
            float tw = cx0 - tx - d.px(24);
            // [UIT 0304] "restart" after the name: the game reads it when it starts (the in-game overlay cannot change it)
            mini::string tag = applies_tag(s);
            float tagw = tag.empty() ? 0 : d.measure(d.reg, d.fs(12), tag).x + d.px(14), nw = tw - (tag.empty() ? 0 : tagw + d.px(10));
            search_marks(d.semi, d.fs(17.5f), {tx, nameY}, s.name, nw);
            d.text_fit(d.semi, d.fs(17.5f), {tx, nameY}, alpha(foc ? pal::text : pal::body, fade), s.name, nw);
            if (!tag.empty()) {
                float gx = mini::floor(tx + mini::min(d.measure(d.semi, d.fs(17.5f), s.name).x, nw) + d.px(10)), gh = mini::floor(d.px(18));
                ImVec2 ts = d.measure(d.reg, d.fs(12), tag);
                float gy = mini::floor(nameY + (d.measure(d.semi, d.fs(17.5f), "Ag").y - gh) / 2);
                d.outline({gx, gy}, {mini::floor(gx + tagw), gy + gh}, alpha(pal::faint, fade), 0, 1);
                d.text(d.reg, d.fs(12), {gx + d.px(7), gy + (gh - ts.y) / 2}, alpha(pal::dim, fade), tag);
            }
            mini::string sub = on ? s.summary : needs_note(i);
            d.text_fit(d.reg, d.fs(14.5f), {tx, nameY + d.px(26)}, alpha(on ? pal::dim : pal::faint, on ? 1.0f : 0.9f), sub, tw);
            control(i, cx0, cx1, (y0 + y1) / 2, foc, fade, live && on);
            // reset icon for a changed row under the mouse (the keyboard/pad use X / Del)
            if (mod && live && dev == Device::Keyboard && hovered({rx0, y0}, {rx1, y1})) {
                ImVec2 c = {cx0 - d.px(22), (y0 + y1) / 2};
                bool hv = hovered({c.x - d.px(12), c.y - d.px(12)}, {c.x + d.px(12), c.y + d.px(12)});
                d.reset_icon(c, d.px(7), hv ? pal::teal : pal::dim);
                hit({c.x - d.px(12), c.y - d.px(12)}, {c.x + d.px(12), c.y + d.px(12)}, -1, [this, i] {
                    set(i, default_value(S[i]));
                    flash(S[i].name + " reset to default");
                });
            }
        }
        d.dl->PopClipRect();
        if (sc > 1) d.rect({lx0 - d.px(16), ly0}, {lx1, ly0 + 1}, pal::line);
        if (sc < maxs - 1) d.rect({lx0 - d.px(16), ly1 - 1}, {lx1, ly1}, pal::line);
        if (maxs > 0) {   // scroll position
            float bx = lx1 + d.px(10), th = mini::max(d.px(30), vh * vh / total);
            float by = ly0 + (vh - th) * (sc / maxs);
            d.rect({bx, by}, {bx + d.px(3), by + th}, alpha(pal::faint, 0.6f), d.px(1.5f));
        }
        if (sosk || (sfield && !searching()) || (searching() && !smatch)) search_panel(lx1 + d.px(40), ptop, W - d.px(56), bottom - d.px(24));
        else if (sv_stage()) sv_stage_draw(!items.empty() && items[focus[tab]].kind == Item::Sv ? sv_row(items[focus[tab]].idx) : nullptr, lx1 + d.px(40), ptop, W - d.px(56), bottom - d.px(24));   // [UIT 0598]
        else detail(lx1 + d.px(40), ptop, W - d.px(56), bottom - d.px(24));
    }

    // ---------------------------------------------------------------- [UIT 0251] search: drawing
    void search_marks(ImFont *f, float size, ImVec2 p, const mini::string &text, float maxw) {   // behind the matched letters
        if (!searching()) return;
        float h = d.measure(f, size, "Ag").y;
        for (auto &r : search_spans(text, swords)) {
            float a = d.measure(f, size, text.substr(0, r.first)).x, b = d.measure(f, size, text.substr(0, r.second)).x;
            if (a >= maxw) break;
            b = mini::min(b, maxw);
            d.rect({p.x + a - d.px(1.5f), p.y - d.px(1)}, {p.x + b + d.px(1.5f), p.y + h + d.px(1)}, alpha(pal::teal, 0.26f), d.px(3));
        }
    }

    void search_field(ImVec2 a, ImVec2 b) {
        bool live = modal.kind == Modal::None, foc = sfield, hov = live && hovered(a, b);
        if (live) hit(a, b, -1, [this] { set_sfield(true); });   // first: the (x) below wins over it
        float r = d.px(8), cy = (a.y + b.y) / 2;
        d.rect(a, b, foc ? pal::focus : hov ? mix(pal::bg, pal::focus, 0.5f) : pal::bg, r);
        d.outline(a, b, foc ? pal::ring : hov ? alpha(pal::teal, 0.6f) : pal::line, r, d.px(foc ? 1.5f : 1.25f));
        ImU32 ic = foc ? pal::teal : pal::dim;   // magnifier
        ImVec2 c = {a.x + d.px(19), cy - d.px(1.5f)};
        d.dl->AddCircle(c, d.px(6), ic, 20, d.px(1.6f));
        d.dl->AddLine({c.x + d.px(4.4f), c.y + d.px(4.4f)}, {c.x + d.px(9), c.y + d.px(9)}, ic, d.px(2));
        float tx = a.x + d.px(36), right = b.x - d.px(12);
        const mini::string &q = query[tab];
        if (!q.empty()) {   // (x): clears, the field keeps (or takes) the focus
            ImVec2 xc = {b.x - d.px(20), cy};
            ImVec2 ha = {xc.x - d.px(15), a.y}, hb = b;
            bool xh = live && hovered(ha, hb);
            d.dl->AddCircleFilled(xc, d.px(10), xh ? pal::teal : pal::raised, 20);
            d.cross(xc, d.px(13), xh ? pal::ink : pal::body);
            if (live) hit(ha, hb, -1, [this] { search_set(""); set_sfield(true); });
            right = xc.x - d.px(16);
        } else if (!foc) {   // the key / button that opens it
            float gw = glyph(G_Search, 0, 0, false);
            glyph(G_Search, right - gw, cy);
            right -= gw + d.px(10);
        }
        float th = d.measure(d.reg, d.fs(16), "Ag").y, tw = 0;
        if (q.empty()) d.text_fit(d.reg, d.fs(16), {tx, cy - th / 2}, pal::faint, "Search " + mini::string(kTabNames[tab]), right - tx);
        else {
            tw = mini::min(d.measure(d.semi, d.fs(16), q).x, right - tx);
            d.text_fit(d.semi, d.fs(16), {tx, cy - th / 2}, pal::text, q, right - tx, true);
        }
        if (foc && (snap || mini::fmod(now, 1.0) < 0.55)) d.rect({tx + tw + d.px(1), cy - th / 2 + d.px(2)}, {tx + tw + d.px(3), cy + th / 2 - d.px(2)}, pal::teal);
    }

    void search_status(float x, float y, float x1) {   // replaces the blurb: how many match here, and on the other tabs
        float fs = d.fs(15.5f);
        mini::string m = smatch ? plural(smatch, "match", "matches") : mini::string("No match here");
        d.text(d.semi, fs, {x, y}, smatch ? pal::teal : pal::gold, m);
        x += d.measure(d.semi, fs, m).x;
        bool first = true;
        for (int t = 1; t < TAB_ABOUT; t++) {
            if (!sother[t]) continue;
            mini::string lead = first ? "   \xC2\xB7   Also: " : "   ";
            mini::string link = mini::string(kTabNames[t]) + " " + num(sother[t]);
            float lw = d.measure(d.reg, fs, lead).x, kw = d.measure(d.semi, fs, link).x;
            if (x + lw + kw > x1) break;
            d.text(d.reg, fs, {x, y}, pal::dim, lead);
            x += lw;
            ImVec2 la = {x, y}, lb = {x + kw, y + d.measure(d.semi, fs, "Ag").y};
            bool hv = modal.kind == Modal::None && hovered(la, lb);
            d.text(d.semi, fs, la, hv ? pal::teal : pal::body, link);
            if (hv) d.rect({la.x, lb.y}, {lb.x, lb.y + d.px(1)}, pal::teal);
            if (modal.kind == Modal::None) hit(la, lb, -1, [this, t] { search_go(t); });
            x += kw;
            first = false;
        }
    }

    // The right panel while searching with nothing to show there: how search works; with a controller, its keyboard
    // (docked here so the results on the left stay visible and filter as it types).
    void search_panel(float x0, float y0, float x1, float y1) {
        d.rect({x0, y0}, {x1, y1}, alpha(pal::panel, 0.94f), d.px(12)), d.outline({x0, y0}, {x1, y1}, pal::line, d.px(12), 1);
        float pad = d.px(32), x = x0 + pad, w = x1 - x0 - pad * 2, y = y0 + pad;
        bool pad_dev = dev == Device::Gamepad;
        mini::string up = mini::string("Search  \xC2\xB7  ") + kTabNames[tab];
        d.text(d.semi, d.fs(14), {x, y}, pal::faint, up);
        y += d.px(28);
        if (!sosk) {
            y += d.text(d.semi, d.fs(27), {x, y}, pal::text, searching() ? "Nothing here" : "Find a setting", w) + d.px(14);
            mini::string body = "Type part of a setting's name, what it does, or its cfg key (TOTK_FPS). ";
            y += d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, body, w) + d.px(24);
            mini::string keys = pad_dev ? ok_name() + " opens the keyboard. Down goes to the results; Up on the first result comes back here. " +
                                              back_name() + " clears the words, " + back_name() + " again leaves. View opens the search from any tab."
                                        : mini::string("Enter or Down goes to the results; Up on the first result comes back here. Esc clears the words, Esc again "
                                          "leaves. Ctrl+F or / opens the search from any tab.");
            y = section(x, y, "Keys", keys + " Each tab keeps its own search; folded groups open for the matches and fold back when it is cleared.", w, pal::dim);
            return;
        }
        // the typed words
        float bh = d.px(52), th = d.measure(d.semi, d.fs(20), "Ag").y;
        ImVec2 a = {x, y}, b = {x + w, y + bh};
        d.rect(a, b, pal::bg, d.px(8));
        d.outline(a, b, pal::teal, d.px(8), d.px(1.5f));
        const mini::string &q = query[tab];
        float ty = y + (bh - th) / 2, tw = 0;
        if (q.empty()) d.text_fit(d.reg, d.fs(18), {x + d.px(18), ty + d.px(1)}, pal::faint, "Search " + mini::string(kTabNames[tab]), w - d.px(40));
        else {
            tw = mini::min(d.measure(d.semi, d.fs(20), q).x, w - d.px(40));
            d.text_fit(d.semi, d.fs(20), {x + d.px(18), ty}, pal::text, q, w - d.px(40), true);
        }
        if (snap || mini::fmod(now, 1.0) < 0.55) d.rect({x + d.px(19) + tw, ty + d.px(2)}, {x + d.px(21) + tw, ty + th - d.px(2)}, pal::teal);
        y += bh + d.px(10);
        mini::string m = !searching() ? mini::string("Results show on the left as you type") : smatch ? plural(smatch, "match", "matches") + " on this tab" : mini::string("No match on this tab");
        int others = 0;
        for (int t = 1; t < TAB_ABOUT; t++) others += sother[t];
        if (searching() && others) m += " \xC2\xB7 " + num(others) + " on other tabs";
        d.text_fit(d.reg, d.fs(14.5f), {x, y}, searching() && !smatch ? pal::gold : pal::faint, m, w);
        y += d.px(30);
        // the keys, at the bottom of the panel
        float kg = d.px(6), kh = d.px(46), kw = mini::min(d.px(56), (w - 9 * kg) / 10);
        float gw = 10 * kw + 9 * kg, gx = x + (w - gw) / 2;
        float ky = mini::max(y + d.px(8), y1 - pad - 5 * kh - 4 * kg);
        for (int r = 0; r < 5; r++) {
            int cols = r == SOSK_SPECIAL_ROW ? 4 : 10;
            float w2 = r == SOSK_SPECIAL_ROW ? (gw - 3 * kg) / 4 : kw;
            for (int c = 0; c < cols; c++) {
                ImVec2 ka = {gx + c * (w2 + kg), ky}, kb = {ka.x + w2, ky + kh};
                bool foc = skr == r && skc == c;
                d.rect(ka, kb, foc ? pal::ring : pal::raised, d.px(7));
                mini::string lbl = r == SOSK_SPECIAL_ROW ? kSearchSpecial[c] : mini::string(1, kSearchRows[r][c]);
                ImFont *f = r == SOSK_SPECIAL_ROW ? d.semi : d.reg;
                float fs = r == SOSK_SPECIAL_ROW ? d.fs(14.5f) : d.fs(18);
                ImVec2 ls = d.measure(f, fs, lbl);
                d.text(f, fs, {ka.x + (w2 - ls.x) / 2, ka.y + (kh - ls.y) / 2}, foc ? pal::ink : pal::body, lbl);
                int rr = r, cc = c;
                hit(ka, kb, -1, [this, rr, cc] { skr = rr, skc = cc; search_key(); });
            }
            ky += kh + kg;
        }
    }

    float section(float x, float y, const char *label, const mini::string &body, float w, ImU32 col = pal::body) {
        if (body.empty()) return y;
        d.text(d.semi, d.fs(14.5f), {x, y}, pal::teal, label);
        y += d.px(23);
        y += d.text(d.reg, d.fs(15.5f), {x, y}, col, body, w);
        return y + d.px(20);
    }

    float badge(float x, float y, const mini::string &t, ImU32 fg, ImU32 bg) {
        ImVec2 ts = d.measure(d.semi, d.fs(12.5f), t);
        float w = ts.x + d.px(20), h = d.px(24);
        d.rect({x, y}, {x + w, y + h}, bg, h / 2);
        d.text(d.semi, d.fs(12.5f), {x + d.px(10), y + (h - ts.y) / 2}, fg, t);
        return w;
    }
    // [UIT 0466] a badge in a row that wraps: on its own line when it would run past x0 + w (one wider than the panel is cut)
    void badge_flow(float &bx, float &y, float x0, float w, const mini::string &t, ImU32 fg, ImU32 bg) {
        float bw = d.measure(d.semi, d.fs(12.5f), t).x + d.px(20);
        if (bx > x0 && bx + bw > x0 + w) bx = x0, y += d.px(32);
        mini::string c = t;
        if (bw > w) {
            while (c.size() > 1 && d.measure(d.semi, d.fs(12.5f), c + "\xE2\x80\xA6").x + d.px(20) > w) c.pop_back();
            while (!c.empty() && ((unsigned char)c.back() & 0xC0) == 0x80) c.pop_back();   // not inside a UTF-8 character
            if (!c.empty()) c.pop_back(), c += "\xE2\x80\xA6";
        }
        bx += badge(bx, y, c, fg, bg) + d.px(8);
    }

    // 0059: the Mods tab's right panel: one mod, or what a Mods button does
    void mod_detail(int k, float x, float y, float w, float y1) {
        const ModfsMod &m = mods.mods[k];
        bool pad_dev = dev == Device::Gamepad;
        int n = mods.nmods;
        d.text_fit(d.semi, d.fs(13), {x, y}, pal::faint, num(k + 1) + " of " + num(n) + " in the load order", w);
        y += d.px(28);
        y += d.text(d.semi, d.fs(27), {x, y}, pal::text, mod_title(k), w) + d.px(6);
        mini::string by;
        if (m.version[0]) by = mini::string("Version ") + m.version;
        if (m.author[0]) by += (by.empty() ? "By " : " \xC2\xB7 by ") + mini::string(m.author);
        if (m.title[0] && SDL_strcmp(m.title, m.name)) by += (by.empty() ? "" : " \xC2\xB7 ") + mini::string("folder ") + m.name;
        if (!by.empty()) y += d.text(d.reg, d.fs(14.5f), {x, y}, pal::dim, by, w) + d.px(8);
        float bx = x;
        badge_flow(bx, y, x, w, m.enabled ? "On" : "Off", m.enabled ? pal::ink : pal::dim, m.enabled ? pal::teal : pal::raised);
        badge_flow(bx, y, x, w, k == 0 ? "Top priority" : "Priority " + num(k + 1), pal::body, pal::raised);
        if (m.unsupported & (MODFS_CODE | MODFS_U_CHEATS | MODFS_U_DLL)) badge_flow(bx, y, x, w, "Some code: not loaded", pal::gold, pal::goldSoft);
        if (m.patches & MODFS_PATCHES) badge_flow(bx, y, x, w, "Code patches: built in at rebuild", pal::teal, pal::tealSoft);
        if (m.nrestbl) badge_flow(bx, y, x, w, "Size table", pal::teal, pal::tealSoft);
        y += d.px(24) + d.px(18);
        auto fits = [&] { return y < y1 - d.px(70); };
        if (!mods_on()) {
            y += d.text(d.reg, d.fs(15), {x, y}, pal::gold, "Load mods is off (Mod settings, below the list): no mod loads until it is on.", w) + d.px(14);
        }
        if (m.description[0] && fits()) {
            mini::string ds = m.description;
            if (ds.size() > 320) ds = ds.substr(0, 317) + "\xE2\x80\xA6";
            y = section(x, y, "About", ds, w);
        }
        if (m.patches && fits()) y = section(x, y, "Code patches", modfs_patches_text(m.patches), w);
        if (m.unsupported && fits()) y = section(x, y, "Cannot load", modfs_unsupported_text(m.unsupported), w, pal::gold);
        if (k < (int)mods_placed.size() && !mods_placed[k].empty() && fits()) {
            mini::vector<mini::string> ps;
            for (auto &l : split(mods_placed[k], '\n')) { mini::string q = l; while (!q.empty() && (q.back() == '\r' || q.back() == ' ')) q.pop_back(); if (!q.empty()) ps.push_back(q); }
            if (!ps.empty()) y = section(x, y, "Placed by file name", placed_text(ps, 3) + " It came as a loose file, so it went to the one game path with that name.", w);
        }
        mini::string files = m.nfiles ? plural(m.nfiles, "file", "files") + ", " + fmt_bytes(m.bytes) + " (its romfs folder)."
                                       : mini::string("No RomFS files, so nothing in it loads.");
        if (m.nnew > 0) {
            files += " " + num(m.nnew) + (m.nnew == 1 ? " is a file" : " are files") + " the game does not have: normal for added content, but a mod that "
                     "only replaces files and shows this may be for another game version (this is 1.4.3).";
            int shown_n = 0;
            for (size_t f = 0; f < mods.nfiles && shown_n < 2; f++)
                if (mods.files[f].mod == k && mods.files[f].vanilla == 0) files += mini::string(shown_n++ ? ", " : " For example ") + mods.files[f].path;
            if (shown_n) files += ".";
        } else if (m.nnew == 0 && m.nfiles) files += " The game has every one of them: it replaces files, adds none.";
        if (m.nrestbl) files += setting_text("TOTK_MODS_RESTBL") == "0" ? " It ships a resource size table: used only when it is the top mod that ships one."
                                                                         : " It ships a resource size table: merged at start with the game's and other mods' tables.";
        if (fits()) y = section(x, y, "Files", files, w);
        mini::string cf;
        if (!m.enabled) cf = "Off: none of its files load, so it takes no files from other mods.";
        else {
            int lines = 0;
            for (int j = 0; j < n && lines < 4; j++)
                if (j != k && mods.pairs && mods.pairs[k * n + j]) cf += (lines++ ? "\n" : "") + mini::string("Wins ") + plural(mods.pairs[k * n + j], "file", "files") + " over " + mod_title(j);
            for (int j = 0; j < n && lines < 6; j++)
                if (j != k && mods.pairs && mods.pairs[j * n + k]) cf += (lines++ ? "\n" : "") + mini::string("Loses ") + plural(mods.pairs[j * n + k], "file", "files") + " to " + mod_title(j) + " (higher)";
            if (cf.empty()) cf = "Shares no files with the other mods that are on.";
        }
        if (fits()) y = section(x, y, "Conflicts", cf, w);
        if (fits()) y = section(x, y, "Change", pad_dev ? ok_name() + " turns it on or off. " + face_name("north") + " picks it up: up / down move it, " + ok_name() +
                                                              " drops it. " + face_name("west") + " uninstalls it."
                                                        : mini::string("Enter or the switch turns it on or off. Ctrl+Up / Ctrl+Down or the arrows on the row move it (M picks it up). Del uninstalls it."), w, pal::dim);
        if (y < y1 - d.px(24)) d.text_fit(d.reg, d.fs(13.5f), {x, y1 - d.px(20)}, pal::faint, join(mods_loaded, m.name), w, true);
    }
    void mods_button_detail(const Item &it, float x, float y, float w, float y1) {
        mini::string title, meta, body, more, more_t;
        ImU32 mc = pal::dim;
        mod_button(it.idx, &title, &meta, &mc);
        switch (it.idx) {
        case B_ModFile:
            body = "Choose one or more downloaded mods (.zip, .7z, .rar or .tar). They're installed and turned on. You can also drop them "
                   "on this window.\n\nUpdating a mod keeps its place in the order. A damaged file changes nothing.";
            more_t = "Not every mod works", more = "Mods with code patches (.ips, .pchtxt) need About > Rebuild the game after you turn them on or off. Mods "
                                    "that replace the game's program, and cheat files, can't be used. For frame rate and resolution, use "
                                    "Performance > Frame rate and Graphics > Upscaling.";
            break;
        case B_ModFolder:
            body = "Choose an unpacked mod. It's copied and turned on; the original stays where it is.\n\nFolders made for a Switch, Yuzu or "
                   "Ryujinx work too, and so does a folder with several mods in it.";
            break;
        case B_ModInbox:
            body = "For a controller: copy mod downloads (.zip, .7z, .rar or folders) into\n" + inbox_dir() +
                   "\nthen press " + (dev == Device::Gamepad ? ok_name() : mini::string("Enter")) + " here. They install oldest first, so the newest ends on "
                   "top, then move to installed\\ (or failed\\ with a note that says why).";
            if (!inbox.empty()) {
                more_t = "WAITING";
                for (size_t k = 0; k < inbox.size() && k < 6; k++) more += (k ? "\n" : "") + inbox[k];
                if (inbox.size() > 6) more += "\n\xE2\x80\xA6";
            }
            break;
        case B_ModAllOn: body = "Turns on every installed mod."; break;
        case B_ModAllOff:
            if (mods_any_on() || !cheats_on_now().empty()) {
                title = "Disable Mods";
                body = "Turns off every mod and cheat, without uninstalling anything. Press it again to turn the same ones back on.";
            } else {
                auto back = mods_before_disable();
                auto cback = cheats_before_disable();
                if (!cback.empty()) {
                    more_t = "TURNS BACK ON";
                    for (auto &c : cback) {   // [UIT 0344] its setting's name
                        int ci = idx(c.c_str());
                        more += mini::string(more.empty() ? "" : "\n") + "Cheat: " + (ci >= 0 ? S[ci].name : c);
                    }
                }
                title = "Enable Mods";
                body = back.empty() ? "Turns on every installed mod." : "Turns on the mods you had on before.";
                if (!back.empty()) {
                    more_t = "TURNS BACK ON";
                    for (size_t k = 0; k < back.size() && k < 8; k++) more += (more.empty() ? "" : "\n") + back[k];
                    if (back.size() > 8) more += "\n\xE2\x80\xA6";
                }
            }
            if (!mods_on()) body += "\n\nLoad mods is off under Mod settings, so no mod is used right now.";
            break;
        case B_ModOpen:
            body = "Opens\n" + mods_dir() + "\nEach mod is a folder there: <Name>\\romfs\\... with the game's own paths. load-order.txt "
                   "keeps the order and which mods are on; a folder it does not list is on and goes on top. README.txt there (written at the "
                   "first install) explains it all. The folder is set in Mod settings below.";
            break;
        default: return;
        }
        y += d.text(d.semi, d.fs(27), {x, y}, pal::text, title, w) + d.px(14);
        y += d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, body, w) + d.px(24);
        if (!more.empty() && y < y1 - d.px(60)) y = section(x, y, more_t.c_str(), more, w, pal::dim);
    }

    void detail(float x0, float y0, float x1, float y1) {
        d.rect({x0, y0}, {x1, y1}, alpha(pal::panel, 0.94f), d.px(12)), d.outline({x0, y0}, {x1, y1}, pal::line, d.px(12), 1);
        float pad = d.px(32), x = x0 + pad, w = x1 - x0 - pad * 2, y = y0 + pad;
        if (items.empty()) return;
        Item &it = items[focus[tab]];
        if (it.kind == Item::Group || (it.kind == Item::Button && it.idx == B_ResetGroup)) {
            mini::vector<int> members;
            int changed = 0, n = group_count(it.gid, &changed, &members);
            mini::string title = it.kind == Item::Group ? it.label : "Reset " + lc_first(group_label(it.gid));
            y += d.text(d.semi, d.fs(27), {x, y}, pal::text, title, w) + d.px(10);
            bool open = expanded.count(it.gid) > 0;
            bool binds = !members.empty() && is_bind(members[0]);
            bool pad_dev = dev == Device::Gamepad;
            mini::string body;
            if (it.kind == Item::Button)
            {
                const char *what = !members.empty() && S[members[0]].type == Type::Key ? "key" : "button";
                body = changed ? mini::string("Puts every ") + what + " in this group back to the game's default (it asks first and lists the changes)."
                               : mini::string("Every ") + what + " in this group is at the game's default.";
            }
            else if (binds) {
                bool pad = S[members[0]].type == Type::Pad;
                body = mini::string(pad ? "Which controller button presses each Switch button in the game." : "Which key presses each Switch button in the game (keyboard play).") +
                       " Pick a Switch button, press " + (pad_dev ? ok_name() : mini::string("Enter or click")) + ", then press the new " + (pad ? "button" : "key") +
                       ". A " + (pad ? "button" : "key") + " that another Switch button uses swaps with it. ";
                body += open ? (pad_dev ? face_name("west") : mini::string("Del")) + " on this heading resets the whole group." : (pad_dev ? "Press " + ok_name() : mini::string("Press Enter or click")) + " to show them.";
            } else if (is_sec(it.gid)) {
                mini::string sl = group_label(it.gid);
                body = mini::string(sl.rfind("Expert tuning", 0) == 0 ? "Fine control over threads, the renderer and the translated game code. The defaults are the tested ones; change one at a time and compare. "
                                    : sl.rfind("Developer tools", 0) == 0 ? "Diagnostics for bug reports and development: profilers, logs, captures and traces. They cost speed and are off by default. " : "") +
                       plural(n, "setting", "settings") + ".";
            } else {
                body = plural(n, "less common setting", "less common settings") + ".";
            }
            y += d.text(d.reg, d.fs(15.5f), {x, y}, pal::body, body, w) + d.px(24);
            d.text(d.semi, d.fs(14.5f), {x, y}, pal::teal, "In this group");
            y += d.px(26);
            for (int i : members) {
                if (y > y1 - pad - d.px(24)) {
                    d.text(d.reg, d.fs(14.5f), {x, y}, pal::dim, "\xE2\x80\xA6");
                    break;
                }
                mini::string v = shown(i);
                ImVec2 vs = d.measure(d.reg, d.fs(14.5f), v);
                float vw = mini::min(vs.x, w * 0.45f);
                d.text_fit(d.reg, d.fs(14.5f), {x, y}, pal::body, S[i].name, w - vw - d.px(16));
                d.text_fit(d.reg, d.fs(14.5f), {x + w - vw, y}, modified(i) ? pal::teal : pal::dim, v, vw);
                y += d.px(25);
            }
            return;
        }
        if (it.kind == Item::Mod) { mod_detail(it.idx, x, y, w, y1 - pad); return; }
        if (it.kind == Item::Sv) { if (const SvRow *r = sv_row(it.idx)) sv_detail(*r, x, y, w, y1 - pad); return; }
        if (it.kind == Item::Button) { mods_button_detail(it, x, y, w, y1 - pad); return; }
        if (it.kind != Item::Row) return;
        int i = it.idx;
        const Setting &s = S[i];
        Value v = val(i);
        bool on = active(i);
        y += d.text(d.semi, d.fs(27), {x, y}, pal::text, s.name, w) + d.px(14);

        // badges
        float bx = x;
        bool mod = modified(i);
        if (s.hasRecommended) {
            Value r = recommended(i);
            if (same(s, v, r)) badge_flow(bx, y, x, w, "Recommended", pal::gold, pal::goldSoft);
            else badge_flow(bx, y, x, w, "Recommended: " + display(s, r), pal::gold, pal::goldSoft);
        }
        if (mod) badge_flow(bx, y, x, w, "Changed", pal::teal, pal::tealSoft);
        // [UIT 0304] when a change takes effect
        mini::string when = s.rebuild ? "Takes effect after the game is rebuilt"   // [UIT 0389]
                          : s.applies == Applies::Live ? "Also in the in-game overlay" : s.applies == Applies::Restart ? "Takes effect when the game starts"
                          : s.applies == Applies::Setup ? "Takes effect the next time the game is built" : "";
        if (!when.empty()) {
            badge_flow(bx, y, x, w, when, pal::body, pal::raised);   // its own line when it does not fit
        }
        if (bx > x) y += d.px(24) + d.px(18);
        else y += d.px(6);

        // warnings
        auto warn = [&](const mini::string &t) {
            float h = d.measure(d.reg, d.fs(14.5f), t, w - d.px(24)).y;
            d.rect({x, y}, {x + d.px(3), y + h}, pal::gold, d.px(1.5f));
            d.text(d.reg, d.fs(14.5f), {x + d.px(14), y}, pal::gold, t, w - d.px(24));
            y += h + d.px(16);
        };
        if (!on) warn(needs_note(i) + ".");
        if (running && s.applies != Applies::Launcher) warn(running_note(s));   // [UIT 0304]
        if (s.key == "TOTK_UPSCALER" && !dll)
            warn("DLSS is unavailable (FSR runs instead): nvngx_dlss.dll and sl.interposer.dll are not in the game folder. "
                 "Extract NVIDIA's Streamline SDK 2.14.16 to the deps\\streamline folder, then use About > Rebuild the game; "
                 "the rebuild puts the DLLs next to the game. The launcher itself never downloads anything.");
        if (v.kind == Value::Custom) warn("ultrainstincttears.cfg has \"" + v.text + "\", which this list does not offer. The game still uses it; change it here to pick a listed value.");
        if (const char *env = SDL_getenv(s.key.c_str()))
            warn(mini::string("Your environment sets ") + s.key + "=" + env + ", which wins over ultrainstincttears.cfg.");

        if (is_bind(i)) {
            bool pad = s.type == Type::Pad;
            if (pad && !pad_connected) warn("No controller is connected.");
            if (!pad) y = section(x, y, "Can't be used", "W A S D and the arrow keys: they move Link and the camera.", w);
        }
        float foot = d.px(40);
        float limit = y1 - pad - foot;
        auto fits = [&](const mini::string &t) { return y + d.px(22) + d.measure(d.reg, d.fs(15.5f), t, w).y <= limit; };
        y += d.text(d.reg, d.fs(16), {x, y}, pal::body, s.detail.empty() ? s.summary : s.detail, w) + d.px(22);
        if (fits(s.tradeoff) && s.tradeoff.rfind("None", 0) != 0) y = section(x, y, "Trade-off", s.tradeoff, w);
        mini::string def = display(s, default_value(s));
        if (s.type == Type::Int || s.type == Type::Float) def += "   (range " + fmt_num(s, s.min) + "\xE2\x80\x93" + fmt_num(s, s.max) + (s.unit.empty() ? "" : " " + s.unit) + ")";
        if (fits(def)) y = section(x, y, "Default", def, w, pal::dim);
        if (fits(s.tip)) y = section(x, y, "Tip", s.tip, w, pal::dim);
        if (fits(s.hint)) y = section(x, y, "Format", s.hint, w, pal::dim);
        // the raw line, for people who read the file
        auto r = raw(i);
        mini::string line = r ? s.key + "=" + *r : s.key + "  (not in ultrainstincttears.cfg: the game default applies)";
        d.rect({x, y1 - pad - d.px(30)}, {x + w, y1 - pad - d.px(29)}, pal::line);
        d.text_fit(d.reg, d.fs(13), {x, y1 - pad - d.px(18)}, pal::faint, line, w);
    }

    // ---------------------------------------------------------------- drawing: Play and About
    void button(int k, ImVec2 a, ImVec2 b, const mini::string &title, const mini::string &sub, Glyph g = G_Move, const char *keys = nullptr) {
        bool foc = focus[tab] == k && modal.kind == Modal::None;
        bool hov = hovered(a, b) && modal.kind == Modal::None;
        float cy = (a.y + b.y) / 2;
        d.rect(a, b, foc ? pal::focus : hov ? mix(pal::panel, pal::focus, 0.5f) : alpha(pal::panel, 0.94f), d.px(10));
        if (foc) d.ring(a, b);
        else d.outline(a, b, pal::line, d.px(10), 1);
        float x = a.x + d.px(24), w = b.x - x - d.px(24);
        float right = 0;
        if (g != G_Move && dev == Device::Gamepad) right = glyph(g, b.x - d.px(20) - glyph(g, 0, 0, false), cy) + d.px(16);
        else if (keys) {
            ImVec2 ks = d.measure(d.reg, d.fs(13.5f), keys);
            d.text(d.reg, d.fs(13.5f), {b.x - d.px(22) - ks.x, cy - ks.y / 2}, pal::faint, keys);
            right = ks.x + d.px(22);
        }
        float th = d.measure(d.semi, d.fs(17), "Ag").y, sh = sub.empty() ? 0 : d.measure(d.reg, d.fs(14), "Ag").y + d.px(3);
        float ty = cy - (th + sh) / 2;
        d.text_fit(d.semi, d.fs(17), {x, ty}, foc ? pal::text : pal::body, title, w - right);
        if (!sub.empty()) d.text_fit(d.reg, d.fs(14), {x, ty + th + d.px(3)}, pal::dim, sub, w - right, sub.find('/') != mini::string::npos || sub.find('\\') != mini::string::npos);
        if (modal.kind == Modal::None) {
            int id = items[k].idx;
            hit(a, b, k, [this, id] { press_button(id); });
        }
    }

    void play_button(int k, ImVec2 a, ImVec2 b) {
        bool foc = focus[tab] == k && modal.kind == Modal::None;
        bool hov = hovered(a, b) && modal.kind == Modal::None;
        ImU32 fill = hov ? mix(pal::gold, pal::text, 0.12f) : pal::gold;
        if (running) fill = mix(pal::gold, pal::panel, 0.55f);
        if (foc) d.ring({a.x - d.px(5), a.y - d.px(5)}, {b.x + d.px(5), b.y + d.px(5)}, 10);
        d.rect(a, b, fill, d.px(6));
        float cy = (a.y + b.y) / 2;
        mini::string t = running ? "Running" : "Play";
        ImVec2 ts = d.measure(d.semi, d.fs(28), t);
        d.text(d.semi, d.fs(28), {(a.x + b.x - ts.x) / 2, cy - ts.y / 2}, pal::ink, t);
        if (dev == Device::Gamepad) {
            float gw = glyph(G_Play, 0, 0, false);
            glyph(G_Play, b.x - d.px(22) - gw, cy);
        } else {
            ImVec2 ks = d.measure(d.semi, d.fs(13), "F5");
            d.text(d.semi, d.fs(13), {b.x - d.px(22) - ks.x, cy - ks.y / 2}, alpha(pal::ink, 0.6f), "F5");
        }
        if (modal.kind == Modal::None) hit(a, b, k, [this] { play(false); });
    }
    // [UIT 0597] a small button, as wide as its word; returns its right edge
    float small_button(int k, float x, float y, const char *t) {
        ImVec2 ts = d.measure(d.semi, d.fs(16), t), a = {x, y}, b = {x + ts.x + d.px(40), y + d.px(46)};
        bool foc = focus[tab] == k && modal.kind == Modal::None, hov = hovered(a, b) && modal.kind == Modal::None;
        d.rect(a, b, foc ? pal::focus : hov ? pal::raised : alpha(pal::panel, 0.9f), d.px(6));
        if (foc) d.ring(a, b);
        else d.outline(a, b, pal::line, d.px(6), 1);
        d.text(d.semi, d.fs(16), {x + d.px(20), y + (d.px(46) - ts.y) / 2}, foc || hov ? pal::text : pal::body, t);
        if (modal.kind == Modal::None) { int id = items[k].idx; hit(a, b, k, [this, id] { press_button(id); }); }
        return b.x;
    }

    mini::string romfs_path() const {
        for (int i = 0; i < (int)S.size(); i++)
            if (S[i].alias == "TOTK_ROMFS") {
                auto r = raw(i);
                if (!r || r->empty()) return {};
                mini::string p = *r;
                bool abs = p[0] == '/' || p[0] == '\\' || (p.size() > 1 && p[1] == ':');
                return abs ? p : join(dir, p);
            }
        return {};
    }

    void play_tab(float W, float H) {
        float top = d.px(76), bottom = H - d.px(58);
        bool live = modal.kind == Modal::None;
        // left, from the bottom up: the small buttons, Play, how long you have played, the name
        float x0 = d.px(64), pw = d.px(390), y = bottom - d.px(44) - d.px(46);
        float bx = x0;
        const char *names[] = {"Play with log", "Open game folder", "Quit"};
        for (int k = 0; k < 3; k++) bx = small_button(k + 1, bx, y, names[k]) + d.px(10);
        y -= d.px(24) + d.px(84);
        play_button(0, {x0, y}, {x0 + pw, y + d.px(84)});
        y -= d.px(26);
        auto up = [&](ImFont *f, float fs, ImU32 c, const mini::string &t, float w) {   // a line above the last
            if (t.empty()) return;
            y -= d.measure(f, d.fs(fs), t, w).y;
            d.text(f, d.fs(fs), {x0, y}, c, t, w);
            y -= d.px(8);
        };
        // what would keep the game from starting, else how long you have played and how the last start went
        mini::string rp = romfs_path();
        SDL_PathInfo pi;
        bool rok = !rp.empty() && SDL_GetPathInfo(rp.c_str(), &pi) && pi.type == SDL_PATHTYPE_DIRECTORY;
        float tw = W * 0.5f - x0;
        if (!exe_found) up(d.semi, 16, pal::gold, "The game isn't built yet: run setup.bat", tw);
        else if (!rok) up(d.semi, 16, pal::gold, rp.empty() ? mini::string("The game's data isn't set up yet: run setup.bat") : "The game's data is missing: " + rp, tw);
        else if (!last_run.empty()) up(d.reg, 15, pal::body, last_run, tw);
        up(d.semi, 18, pal::text, play_time_text(), tw);   // [UIT 0481]
        y -= d.px(22);
        float nw = d.px(460), nh = nw / kNameBig;
        if (name_big) d.dl->AddImage((ImTextureID)(intptr_t)name_big, {x0, y - nh}, {x0 + nw, y});
        else d.text(d.semi, d.fs(46), {x0, y - d.px(56)}, pal::text, "Ultra Instinct Tears");

        // right: the settings changed most (the same rows as in Settings), the mods, and two buttons
        int n = (int)items.size();
        float rh = d.px(47), px = W - d.px(64) - d.px(470), px1 = W - d.px(64), ph = d.px(58) + rh * (n - kPlaySide) + d.px(12), py = bottom - d.px(44) - ph;
        d.rect({px, py}, {px1, py + ph}, alpha(pal::panel, 0.94f), d.px(8)), d.outline({px, py}, {px1, py + ph}, pal::line, d.px(8), 1);
        d.text(d.semi, d.fs(18), {px + d.px(24), py + d.px(20)}, pal::text, "Quick settings");
        float ry = py + d.px(58);
        for (int k = kPlaySide; k < n; k++, ry += rh) {
            Item &it = items[k];
            ImVec2 a = {px + d.px(8), ry}, b = {px1 - d.px(8), ry + rh};
            bool foc = focus[tab] == k && live, hov = live && hovered(a, b);
            float cy = ry + rh / 2, lx = px + d.px(24), rx = px1 - d.px(24);
            if (k > kPlaySide) d.rect({lx, ry}, {rx, ry + 1}, pal::line);
            if (foc) d.rect(a, b, pal::focus, d.px(6)), d.ring(a, b);
            else if (hov) d.rect(a, b, alpha(pal::raised, 0.7f), d.px(6));
            ImVec2 ts = d.measure(d.semi, d.fs(16), "Ag");
            if (live) hit(a, b, k, [this, k] { focus[tab] = k; accept_item(); });
            if (it.kind == Item::Row) {
                bool on = active(it.idx);
                float cw = d.px(230);
                d.text_fit(d.semi, d.fs(16), {lx, cy - ts.y / 2}, foc ? pal::text : on ? pal::body : pal::faint, S[it.idx].name, rx - lx - cw - d.px(8));
                control(it.idx, rx - cw, rx, cy, foc, on ? 1.0f : 0.45f, live && on);
                continue;
            }
            const char *t = it.idx == B_GoMods ? "Mods" : it.idx == B_Recommend ? "Recommended for this PC" : "Reset all settings";
            d.text(d.semi, d.fs(16), {lx, cy - ts.y / 2}, foc ? pal::text : pal::body, t);
            mini::string v;
            ImU32 vc = pal::dim;
            if (it.idx == B_GoMods) {
                int on = 0, bad = 0;
                for (int m = 0; m < mods.nmods; m++) on += mods.mods[m].enabled, bad += mods.mods[m].enabled && (mods.mods[m].unsupported & (MODFS_CODE | MODFS_U_EMPTY)) != 0;
                v = mods.nmods == 0 ? mini::string("None") : !mods_on() ? mini::string("Off") : num(on) + " of " + num(mods.nmods) + " on";
                if (mods.nmods && mods_on() && bad) v += ", " + num(bad) + " can't load fully", vc = pal::gold;
                if (!inbox.empty()) v = num((long long)inbox.size()) + " to install", vc = pal::gold;
            }
            float vx = rx - d.px(18);
            if (!v.empty()) d.text(d.semi, d.fs(16), {vx - d.measure(d.semi, d.fs(16), v).x, cy - ts.y / 2}, vc, v);
            d.chevron({rx - d.px(5), cy}, d.px(5), foc ? pal::gold : pal::dim, 0);
        }
    }

    void about_tab(float W, float H) {
        float top = d.px(76);
        float x0 = d.px(96), x1 = x0 + d.px(470);
        float y = top + d.px(64);
        y += d.text(d.semi, d.fs(30), {x0, y}, pal::text, "About") + d.px(14);
        y += d.text(d.reg, d.fs(16), {x0, y}, pal::body,
                    "Version " + ver_shown(ULTRS_VERSION) + " (" + ULTRS_COMMIT + ")\nTears of the Kingdom 1.4.3, rebuilt for PC from your own copy", x1 - x0) + d.px(28);
        const char *t[] = {"Open game folder", "Open ultrainstincttears.cfg", "Open logs folder", "Open save backups", "Install update",
                           "Rebuild the game", "Report a problem", "Faster game code (PGO)", "Compare benchmarks"};
        auto rc = rebuild_changes();
        mini::string sub[] = {dir, "", "", "",
                              under_recomplauncher() ? mini::string(kRlUpdates)   // [UIT 0540]
                              : update_avail ? ver_shown(avail_tag) + " is out on GitHub: see what is new and install it"   // [UIT 0320]
                                           : mini::string(""),
                              rc.empty() ? mini::string("Your saves and settings are kept")   // [UIT 0389]
                                         : rebuild_names(rc) + (rc.size() == 1 ? " is" : " are") + " waiting: rebuild to apply " + (rc.size() == 1 ? "it" : "them"),
                              "Makes a zip of the newest log and your settings",
                              "Tunes the game code to how you play, in three steps",
                              "Your last two Shift+F8 runs"};
        for (int k = 0; k < 9; k++) {   // [UIT 0389] a little tighter, so the list still ends above the footer; [UIT 0572] nine
            button(k, {x0, y}, {x1, y + d.px(49)}, t[k], sub[k]);
            y += d.px(54);
        }
        y += d.px(14);
        d.text_fit(d.reg, d.fs(13.5f), {x0, y}, pal::faint, cfg.path, x1 - x0, true);

        float rx0 = mini::max(x1 + d.px(80), W * 0.47f), rx1 = W - d.px(96);
        float ry = top + d.px(70);
        d.text(d.semi, d.fs(14.5f), {rx0, ry}, pal::teal, "Controls");
        ry += d.px(30);
        float c1 = rx0 + (rx1 - rx0) * 0.32f, c2 = rx0 + (rx1 - rx0) * 0.58f;
        const char *rows[][3] = {
            {"", "Controller", "Keyboard and mouse"},
            {"Move", "D-pad, left stick", "Arrow keys, hover"},
            {"Change a value", "A, then left / right", "Left / right (Shift: faster), click, drag"},
            {"Select, toggle", "A", "Enter, Space, click"},
            {"Back", "B", "Esc"},
            {"Reset to default", "X", "Del, Backspace, \xE2\x86\xBA icon"},
            {"Switch tab", "LB / RB", "Q / E, Tab, 1\xE2\x80\x93" "9, click"},
            {"Next section", "LT / RT", "PgUp / PgDn"},
            {"Play", "Start", "F5 (Ctrl+L: with log)"},
        };
        for (auto &r : rows) {
            bool head = r[0][0] == 0;
            ImU32 c = head ? pal::faint : pal::body;
            ImFont *f = head ? d.semi : d.reg;
            float fs = head ? d.fs(13.5f) : d.fs(15);
            d.text(d.reg, fs, {rx0, ry}, pal::dim, r[0]);
            d.text_fit(f, fs, {c1, ry}, c, r[1], c2 - c1 - d.px(12));
            d.text_fit(f, fs, {c2, ry}, c, r[2], rx1 - c2);
            ry += d.px(head ? 30 : 29);
        }
        ry += d.px(26);
        d.text(d.semi, d.fs(14.5f), {rx0, ry}, pal::teal, "In game");
        ry += d.px(28);
        // [UIT 0466] each key with its action as one piece: a narrow window wraps between pieces, never inside one
        mini::vector<mini::string> keys = {"F7  mark in log", "Shift+F7  frame capture", "F8  FSR on / off", "F9  sharpness",
                                           "F10  DLSS on / off", "F11, Alt+Enter  fullscreen"};
        if (setting_text("TOTK_OVERLAY") != "0") {   // [UIT 0173] the in-game overlay's key and controller combo, as set
            mini::string k = setting_text("TOTK_OVERLAY_KEY"), p = setting_text("TOTK_OVERLAY_PAD");
            const char *pad = p.empty() ? "hold L3 + R3" : p == "misc1" ? "hold Share" : p == "touchpad" ? "hold the touchpad"
                              : p == "guide" ? "hold Guide / PS / Home"   // [UIT 0271]
                              : p == "leftstick+rightstick,guide" ? "hold L3 + R3 or Guide"
                              : p == "back+start" ? "hold Minus + Plus"   // [UIT 0455]
                              : p == "none" ? "keyboard only" : nullptr;
            keys.insert(keys.begin(), (k.empty() ? mini::string("F1") : k) + (pad ? mini::string(" (") + pad + ")" : mini::string()) + "  overlay");
        }
        {
            float kx = rx0, lh = d.measure(d.reg, d.fs(15), "Ag").y + d.px(6), kgap = d.px(26);
            for (auto &kl : keys) {
                float kw = d.measure(d.reg, d.fs(15), kl).x;
                if (kx > rx0 && kx + kw > rx1) kx = rx0, ry += lh;
                d.text_fit(d.reg, d.fs(15), {kx, ry}, pal::body, kl, rx1 - kx);
                kx += kw + kgap;
            }
            ry += lh + d.px(24);
        }
        d.text(d.semi, d.fs(14.5f), {rx0, ry}, pal::teal, "Licences");
        ry += d.px(28);
        d.text(d.reg, d.fs(14), {rx0, ry}, pal::dim,
               "Based on UltraTears by kuraeow. With code from totk-pc-recomp, MacNativeGames, Ryujinx and SkyboundTOTK (MIT).\n"
               "Ultra Instinct Tears and this launcher: GPL-3.0.  SDL 3: zlib.  Dear ImGui: MIT.  Inter: SIL OFL 1.1.\n"
               "NSP install: hactool (ISC) with mbed TLS (Apache-2.0), cJSON, LZ4 and ConvertUTF. Full notices: NOTICE.\n"
               "Not affiliated with or endorsed by Nintendo. You need your own legally dumped copy of the game.", rx1 - rx0);
    }

    // ---------------------------------------------------------------- drawing: dialogs
    // [UIT 0466] The dialog buttons in rows that fit the dialog's inner width iw: in order, right aligned, filled from
    // the end so the last row (the main button's) is the full one; a label wider than the dialog gets a smaller font.
    struct BtnLay { int id; mini::string t; float x, y, w, fs; };
    mini::vector<BtnLay> modal_layout(const mini::vector<mini::pair<int, mini::string>> &bs, float iw, float bh, float gap, int *rows) {
        mini::vector<BtnLay> out;
        for (auto &b : bs) {
            float tw = d.measure(d.semi, d.fs(16), b.second).x, w = mini::max(d.px(132), tw + d.px(48)), fs = 16;
            if (w > iw) { w = iw; fs = mini::max(11.0f, 16 * (iw - d.px(24)) / mini::max(tw, 1.0f)); }
            out.push_back({b.first, b.second, 0, 0, w, fs});
        }
        int n = (int)out.size(), row = 0, end = n;
        // rows from the bottom up: each takes buttons from the end of what is left while they fit
        while (end > 0) {
            int k = end - 1;
            float used = out[k].w;
            while (k > 0 && used + gap + out[k - 1].w <= iw + 0.5f) used += gap + out[--k].w;
            float x = iw - used;
            for (int j = k; j < end; j++) { out[j].x = x; out[j].y = -(float)row * (bh + gap); x += out[j].w + gap; }
            end = k, row++;
        }
        if (rows) *rows = mini::max(row, 1);
        return out;
    }
    float modal_button(ImVec2 a, float h, const mini::string &t, bool foc, bool danger, int id, float fw = 0, float fsz = 16) {
        ImVec2 ts = d.measure(d.semi, d.fs(fsz), t);
        float w = fw > 0 ? fw : mini::max(d.px(132), ts.x + d.px(48));
        ImVec2 b = {a.x + w, a.y + h};
        bool hov = hovered(a, b);
        d.rect(a, b, foc ? pal::ring : hov ? pal::focus : pal::raised, d.px(8));
        if (hov && !foc) d.outline(a, b, alpha(pal::teal, 0.6f), d.px(8));
        ImU32 c = foc ? pal::ink : danger ? pal::gold : pal::body;
        d.text(d.semi, d.fs(fsz), {a.x + (w - ts.x) / 2, a.y + (h - ts.y) / 2}, c, t);
        Hit mb;
        mb.a = a, mb.b = b;
        modal_btns.push_back(mb);
        hit(a, b, -1, [this, id] {
            if (modal.kind == Modal::Edit) { if (id == 0) edit_done(); else close_modal(); }
            else if (modal.kind == Modal::Bind) { if (id == 2) bind_clear(); else bind_cancel("Cancelled"); }
            else modal_press(id);
        });
        return w;
    }

    // [UIT 0431] The busy dialog. [UIT 0378] Calm and short: the title ("Installing the update"); one status line
    // ("Preparing the game (2 of 4)", "Almost done"); the bar, whose fill eases to the percent while a soft light runs
    // over it all the time (a sliding segment when there is no percent); "Elapsed 5:34" and the percent under it; one
    // reassuring line; after a real stall a gentle note; the last lines when Show details is open; the buttons.
    void draw_busy(float W, float H) {
        float t = snap ? 1.0f : mini::min(1.0f, (float)(now - modal.open_t) / 0.14f);
        float e = 1 - (1 - t) * (1 - t);
        if (!inst.on) d.rect({0, 0}, {W, H}, alpha(IM_COL32(3, 11, 15, 255), 0.76f * e));   // [UIT 0597] the installer: the map shows
        bool list = plan_shown();   // [UIT 0418] the step list on the left
        float pad = d.px(34), lw = list ? d.px(250) : 0, gap = list ? d.px(28) : 0;
        float w = mini::min(W - d.px(40), d.px(list ? 900 : 600)), fw = w - pad * 2, iw = fw - lw - gap;
        bool lt = long_task(), longer = lt && taking_long();
        mini::string head = busy_status(), counts = count_line(), cpu_l = lt ? cpu_line() : mini::string();
        mini::string safe = lt ? "You can keep using your PC. Please keep this window open." : mini::string();
        mini::string stall = longer ? "This is taking longer than usual. It may still finish; you can leave it running." : mini::string();
        auto btns = busy_buttons();
        float line_h = d.px(18), row = d.px(30);
        float title_h = d.measure(d.semi, d.fs(24), modal.title, fw).y + d.px(16);
        float head_h = head.empty() ? 0 : d.measure(d.reg, d.fs(17), head, iw).y;
        float safe_h = safe.empty() ? 0 : d.measure(d.reg, d.fs(14), safe, iw).y;
        float stall_h = stall.empty() ? 0 : d.measure(d.reg, d.fs(14.5f), stall, iw - d.px(20)).y;
        float rh = head_h + d.px(16) + d.px(8) + d.px(10) + d.px(20);   // status, bar, elapsed and percent
        if (list) rh += d.px(24);                                        // the counts (kept when empty: no jumping)
        if (lt) rh += d.px(22);                                          // the CPU line
        if (!safe.empty()) rh += d.px(14) + safe_h;
        if (!stall.empty()) rh += d.px(14) + stall_h;
        float lh = list ? busy.plan.size() * row : 0;
        float h = pad + title_h + mini::max(rh, lh);
        if (busy.details) h += d.px(16) + line_h * 12 + d.px(24);
        // [UIT 0466] the buttons wrap to another row rather than run past the dialog's edge
        int brows = btns.empty() ? 0 : 1;
        {
            float bx = 0;
            for (auto &bt : btns) {
                float bw = d.measure(d.semi, d.fs(14), bt.label).x + d.px(28);
                if (bx > 0 && bx + bw > fw) bx = 0, brows++;
                bx += bw + d.px(10);
            }
        }
        if (brows) h += d.px(20) + brows * d.px(38) + (brows - 1) * d.px(10);
        h += pad;
        float x0 = (W - w) / 2, y0 = mini::max(d.px(8), (H - h) / 2) + (1 - e) * d.px(14);
        d.rect({x0, y0}, {x0 + w, y0 + h}, pal::panel, d.px(14));
        d.outline({x0, y0}, {x0 + w, y0 + h}, pal::line, d.px(14));
        float fx0 = x0 + pad, y = y0 + pad;
        d.text(d.semi, d.fs(24), {fx0, y}, pal::text, modal.title, fw);
        y += title_h;
        float top = y;
        float pulse = snap ? 1.0f : 0.45f + 0.55f * (float)mini::fabs(mini::fmod(now * 1.2, 2.0) - 1.0);
        if (list) {   // [UIT 0418] the steps, ticked off: done ones with a check, the current one with a soft pulse
            for (int k = 0; k < (int)busy.plan.size(); k++) {
                int cur = busy.at - 1;
                bool done = k < cur, here = k == cur;
                ImVec2 c = {fx0 + d.px(9), y + row / 2};
                if (done) { d.dl->AddCircleFilled(c, d.px(9), alpha(pal::teal, 0.22f), 20); d.check(c, d.px(10), pal::teal); }
                else if (here) { d.dl->AddCircle(c, d.px(9), pal::teal, 20, d.px(2)); d.dl->AddCircleFilled(c, d.px(4.5f) * (0.75f + 0.25f * pulse), alpha(pal::teal, pulse), 16); }
                else d.dl->AddCircle(c, d.px(8), pal::line, 20, d.px(1.5f));
                if (k + 1 < (int)busy.plan.size()) d.rect({c.x - d.px(0.75f), c.y + d.px(10)}, {c.x + d.px(0.75f), c.y + row - d.px(10)}, done ? alpha(pal::teal, 0.5f) : pal::line);
                d.text_fit(here ? d.semi : d.reg, d.fs(14), {fx0 + d.px(28), y + (row - d.fs(14)) / 2 - d.px(2)}, here ? pal::text : done ? pal::dim : pal::faint,
                           busy.plan[k], lw - d.px(28));
                y += row;
            }
            d.rect({fx0 + lw + gap / 2, top}, {fx0 + lw + gap / 2 + 1, top + mini::max(rh, lh)}, alpha(pal::line, 0.8f));
        }
        float x = fx0 + lw + gap;
        y = top;
        if (!head.empty()) d.text(d.reg, d.fs(17), {x, y}, pal::body, head, iw);
        y += head_h + d.px(16);
        // the bar: the fill eases to the percent; a soft light runs over it every 1.8 s, so it is never still
        ImVec2 a = {x, y}, b = {x + iw, y + d.px(8)};
        float r = d.px(4);
        d.rect(a, b, pal::raised, r);
        float ph = snap ? 0.45f : (float)mini::fmod(now / 1.8, 1.0);
        if (modal.pct >= 0) {
            float fx = x + iw * mini::min(1.0f, busy.shown / 100.0f);
            if (fx > x + d.px(2)) d.rect(a, {fx, b.y}, pal::teal, r);
            float sw = iw * 0.22f, sx = x - sw + (iw + sw) * ph, mid = sx + sw / 2;
            ImU32 c0 = IM_COL32(255, 255, 255, 0), c1 = IM_COL32(255, 255, 255, 46);
            d.dl->PushClipRect(a, b, true);
            d.dl->AddRectFilledMultiColor({sx, a.y}, {mid, b.y}, c0, c1, c1, c0);
            d.dl->AddRectFilledMultiColor({mid, a.y}, {sx + sw, b.y}, c1, c0, c0, c1);
            d.dl->PopClipRect();
        } else {   // no percent: a segment slides back and forth
            float k = snap ? 0.5f : (float)mini::fabs(mini::fmod(now / 1.2, 2.0) - 1.0);
            float sw = iw * 0.28f, sx = x + (iw - sw) * (k * k * (3 - 2 * k));
            d.rect({sx, a.y}, {sx + sw, b.y}, pal::teal, r);
        }
        y += d.px(8) + d.px(10);
        d.text(d.reg, d.fs(14), {x, y}, pal::faint, "Elapsed " + clock_text(now - busy.t0));
        if (modal.pct >= 0) {
            mini::string pc = num((long long)modal.pct) + "%";
            ImVec2 rs = d.measure(d.semi, d.fs(14), pc);
            d.text(d.semi, d.fs(14), {x + iw - rs.x, y}, pal::dim, pc);
        }
        y += d.px(20);
        if (list) {   // [UIT 0418] the counts inside the step
            if (!counts.empty()) d.text_fit(d.semi, d.fs(15), {x, y + d.px(4)}, pal::teal, counts, iw);
            y += d.px(24);
        }
        if (lt) {   // [UIT 0418] the CPU: a tiny meter and "CPU 87%", every second
            int c = cpu_pct();
            for (int k = 0; k < 4; k++) {
                bool lit = c >= 0 && (c > k * 25 || (k == 0 && c > 0));
                float bh = d.px(5 + 2.5f * k);
                d.rect({x + k * d.px(5), y + d.px(16) - bh}, {x + k * d.px(5) + d.px(3), y + d.px(16)}, lit ? pal::teal : pal::line, d.px(1));
            }
            if (!cpu_l.empty()) d.text(d.reg, d.fs(14), {x + d.px(26), y + d.px(2)}, pal::dim, cpu_l);
            y += d.px(22);
        }
        if (!safe.empty()) { y += d.px(14); d.text(d.reg, d.fs(14), {x, y}, pal::dim, safe, iw); y += safe_h; }
        if (!stall.empty()) {
            y += d.px(14);
            d.dl->AddCircleFilled({x + d.px(5), y + d.px(10)}, d.px(4), alpha(pal::gold, pulse), 20);
            d.text(d.reg, d.fs(14.5f), {x + d.px(20), y}, pal::gold, stall, iw - d.px(20));
            y += stall_h;
        }
        y = top + mini::max(rh, lh);
        if (busy.details) {
            y += d.px(16);
            ImVec2 la = {fx0, y}, lb = {fx0 + fw, y + line_h * 12 + d.px(24)};
            d.rect(la, lb, pal::bg, d.px(8));
            d.outline(la, lb, pal::line, d.px(8));
            auto ls = split(busy.tail.empty() ? mini::string("(nothing yet)") : busy.tail, '\n');
            int first = mini::max(0, (int)ls.size() - 12);
            float ly = y + d.px(12);
            for (int k = first; k < (int)ls.size(); k++, ly += line_h) d.text_fit(d.reg, d.fs(13), {fx0 + d.px(12), ly}, pal::dim, ls[k], fw - d.px(24));
            y = lb.y;
        }
        if (!btns.empty()) {
            y += d.px(20);
            float bx = fx0;
            busy.focus = mini::min(busy.focus, (int)btns.size() - 1);
            for (int k = 0; k < (int)btns.size(); k++) {
                ImVec2 ts = d.measure(d.semi, d.fs(14), btns[k].label);
                float bw = mini::min(ts.x + d.px(28), fw), bh = d.px(38);
                if (bx > fx0 && bx + bw > fx0 + fw) bx = fx0, y += bh + d.px(10);
                ImVec2 ba = {bx, y}, bb = {bx + bw, y + bh};
                bool foc = dev == Device::Gamepad && busy.focus == k, hov = hovered(ba, bb);
                d.rect(ba, bb, foc ? pal::ring : hov ? pal::focus : pal::raised, d.px(8));
                if (hov && !foc) d.outline(ba, bb, alpha(pal::teal, 0.6f), d.px(8));
                d.text(d.semi, d.fs(14), {bx + (bw - ts.x) / 2, y + (bh - ts.y) / 2}, foc ? pal::ink : pal::body, btns[k].label);
                hit(ba, bb, -1, [this, k] { auto bs = busy_buttons(); if (k < (int)bs.size()) { busy.focus = k; bs[k].fn(); } });
                bx += bw + d.px(10);
            }
        }
    }

    // [UIT 0377] The release notes: headings in the semibold face with space above, paragraphs wrapped, list items with
    // a hanging indent (the marker on its own, the text wrapping under itself). Returns the height; draw=false measures.
    float notes_draw(const mini::vector<ut::NoteBlock> &bs, float x, float y, float iw, bool draw) {
        using ut::NoteBlock;
        float y0 = y, fs = d.fs(15.5f);
        for (size_t i = 0; i < bs.size(); i++) {
            const NoteBlock &b = bs[i];
            bool list = b.kind == NoteBlock::Bullet || b.kind == NoteBlock::Number;
            bool prev_list = i && (bs[i - 1].kind == NoteBlock::Bullet || bs[i - 1].kind == NoteBlock::Number);
            if (i) y += b.kind == NoteBlock::Heading ? d.px(16) : list && prev_list ? d.px(5) : bs[i - 1].kind == NoteBlock::Heading ? d.px(6) : d.px(10);
            if (b.kind == NoteBlock::Heading) {
                float hs = d.fs(b.level <= 1 ? 19.0f : b.level == 2 ? 17.0f : 15.5f);
                ImU32 c = b.level <= 2 ? pal::text : pal::body;
                y += draw ? d.text(d.semi, hs, {x, y}, c, b.text, iw) : d.measure(d.semi, hs, b.text, iw).y;
            } else if (list) {
                float ind = b.level ? d.px(20) : 0;
                float mw = b.kind == NoteBlock::Bullet ? d.px(18) : mini::max(d.px(24), d.measure(d.semi, fs, b.marker).x + d.px(8));
                if (draw) d.text(d.semi, fs, {x + ind + (b.kind == NoteBlock::Bullet ? d.px(3) : 0), y}, pal::teal, b.marker);
                float tw = iw - ind - mw;
                y += draw ? d.text(d.reg, fs, {x + ind + mw, y}, pal::body, b.text, tw) : d.measure(d.reg, fs, b.text, tw).y;
            } else {
                y += draw ? d.text(d.reg, fs, {x, y}, pal::body, b.text, iw) : d.measure(d.reg, fs, b.text, iw).y;
            }
        }
        return y - y0;
    }

    void draw_modal(float W, float H) {
        if (modal.busy && modal.kind == Modal::Message) { draw_busy(W, H); return; }   // [UIT 0431]
        float t = snap ? 1.0f : mini::min(1.0f, (float)(now - modal.open_t) / 0.14f);
        float e = 1 - (1 - t) * (1 - t);
        d.rect({0, 0}, {W, H}, alpha(IM_COL32(3, 11, 15, 255), 0.76f * e));
        bool edit_m = modal.kind == Modal::Edit;
        bool osk = edit_m && dev == Device::Gamepad;
        float w = d.px(edit_m ? 720 : 620), pad = d.px(36), iw = w - pad * 2;
        // measure
        float h = pad;
        float title_h = d.measure(d.semi, d.fs(24), modal.title, iw).y;
        h += title_h + d.px(14);
        mini::string body = modal.body;
        const Setting *s = edit_m && modal.setting >= 0 ? &S[modal.setting] : nullptr;   // [UIT 0475] null: a save field
        if (edit_m && s) {
            if (s->type == Type::Int || s->type == Type::Float)
                body = mini::string(s->type == Type::Int ? "A whole number" : "A number") + " from " + fmt_num(*s, s->min) + " to " + fmt_num(*s, s->max) +
                       (s->unit.empty() ? "" : " (" + s->unit + ")") + ". Leave it empty for the default.";
            else body = s->hint.empty() ? "Leave it empty to remove the line and use the default." : s->hint + (inst.on ? "." : ". Leave it empty for the default.");
        }
        bool bind_m = modal.kind == Modal::Bind;
        mini::string now_line;
        if (bind_m) {
            const Setting &bs = S[modal.setting];
            bool pad = modal.bind_pad;
            body = pad ? "Press the controller button or trigger that should press Switch " + bs.name + " in the game."
                       : "Press the key or mouse button that should press Switch " + bs.name + " in the game.";
            body += pad ? " Every controller button binds here, so cancel with the mouse, Esc, or by waiting."
                        : mini::string(" Esc cancels") + (dev == Device::Gamepad ? " (" + back_name() + " on the controller)" : mini::string()) + ", Delete clears it.";
            body += " A " + mini::string(pad ? "button" : "key") + " another Switch button uses swaps with it.";
            now_line = "Now: " + bind_labels(modal.setting) + "     Default: " + display(bs, default_value(bs));
        }
        if (modal.ask_confirm) body = ask_confirm_body();
        float body_h = body.empty() ? 0 : d.measure(d.reg, d.fs(16), body, iw).y;
        h += body_h + (body.empty() && !modal.notes.empty() ? 0 : d.px(20));
        auto rel_h = [&] {
            float k = notes_draw(modal.notes, 0, 0, iw, false) + d.px(16);
            if (!modal.link.empty()) k += d.px(34);
            if (!modal.after.empty()) k += d.measure(d.reg, d.fs(14.5f), modal.after, iw).y + d.px(18);
            return modal.notes.empty() ? 0.0f : k;
        };
        float notes_h = rel_h();
        if (bind_m) h += d.px(124);
        float pic_h = d.px(168);
        if (modal.ask_confirm) h += pic_h + d.px(18);     // [UIT 0270] the two layouts as pictures                       // the "press now" box, the current binding, the error line
        float pick_h = d.px(70), pick_g = d.px(10);
        if (!modal.picks.empty()) h += modal.picks.size() * (pick_h + pick_g) + d.px(10);   // [UIT 0570]
        int nrows = mini::min((int)modal.rows.size(), 9);
        float row_h = d.px(30);
        if (nrows) h += nrows * row_h + (modal.rows.size() > 9 ? row_h : 0) + d.px(16);
        float key_w = d.px(52), key_h = d.px(46), kg = d.px(6);
        if (edit_m) {
            h += d.px(58) + d.px(10);                   // input
            h += d.px(26);                              // error line
            if (osk) h += 5 * (key_h + kg) + d.px(14);
        }
        if (modal.pct >= 0) h += d.px(34);               // [UIT 0036] the progress bar
        // buttons: [UIT 0466] in as many rows as they need to stay inside the dialog
        mini::vector<mini::pair<int, mini::string>> bs;
        if (edit_m) bs = {{1, "Cancel"}, {0, s ? "Save" : "OK"}};
        else if (bind_m) bs = {{2, "Clear"}, {1, "Cancel"}};
        else for (int id : modal_order()) if (id < Modal::PICK) bs.push_back({id, id == 0 ? modal.ok : id == 1 ? modal.cancel : modal.alt});
        float bh = d.px(50), bgap = d.px(10);
        int brows = 1;
        auto lay = modal_layout(bs, iw, bh, bgap, &brows);
        if (!modal.busy) h += bh + (brows - 1) * (bh + bgap);
        h += pad;
        if (!modal.notes.empty()) {   // [UIT 0377] taller than the window (a small one): whole blocks off the end
            while (h + notes_h > H - d.px(24) && modal.notes.size() > 1) {
                modal.notes.pop_back();
                while (modal.notes.size() > 1 && modal.notes.back().kind == ut::NoteBlock::Heading) modal.notes.pop_back();
                if (!modal.link.empty()) modal.link_label = "Full notes on the release page";
                float k = rel_h();
                h -= notes_h - k, notes_h = k;
            }
            h += notes_h;
        }
        float x0 = (W - w) / 2, y0 = (H - h) / 2 + (1 - e) * d.px(14);
        modal_box_a = {x0, y0}, modal_box_b = {x0 + w, y0 + h};
        d.rect({x0, y0}, {x0 + w, y0 + h}, pal::panel, d.px(14));
        d.outline({x0, y0}, {x0 + w, y0 + h}, pal::line, d.px(14));
        float x = x0 + pad, y = y0 + pad;
        y += d.text(d.semi, d.fs(24), {x, y}, pal::text, modal.title, iw) + d.px(14);
        if (!body.empty()) y += d.text(d.reg, d.fs(16), {x, y}, pal::body, body, iw);
        y += body.empty() && !modal.notes.empty() ? 0 : d.px(20);
        if (!modal.notes.empty()) {   // [UIT 0377]
            y += notes_draw(modal.notes, x, y, iw, true) + d.px(16);
            if (!modal.link.empty()) {
                float cy = y + d.px(13), gx = x;
                gx += glyph(G_Grab, gx, cy) + d.px(10);
                ImVec2 ls = d.measure(d.semi, d.fs(15), modal.link_label);
                bool hov = hovered({x, y}, {gx + ls.x, y + d.px(26)});
                d.text(d.semi, d.fs(15), {gx, cy - ls.y / 2}, hov ? pal::text : pal::teal, modal.link_label);
                d.rect({gx, cy + ls.y / 2}, {gx + ls.x, cy + ls.y / 2 + d.px(1)}, alpha(hov ? pal::text : pal::teal, 0.5f));
                mini::string url = modal.link;
                hit({x, y}, {gx + ls.x, y + d.px(26)}, -1, [this, url] { open_link(url); });
                y += d.px(34);
            }
            if (!modal.after.empty()) y += d.text(d.reg, d.fs(14.5f), {x, y}, pal::dim, modal.after, iw) + d.px(18);
        }
        for (int r = 0; r < nrows; r++) {
            auto &row = modal.rows[r];
            ImVec2 cs = d.measure(d.reg, d.fs(15), row.second);
            float cw = mini::min(cs.x, iw * 0.55f);
            d.text_fit(d.reg, d.fs(15), {x, y + d.px(4)}, pal::dim, row.first, iw - cw - d.px(16));
            d.text_fit(d.reg, d.fs(15), {x + iw - cw, y + d.px(4)}, row.second == "not installed" ? pal::gold : pal::teal, row.second, cw);   // a mod install that failed
            d.rect({x, y + row_h - 1}, {x + iw, y + row_h}, alpha(pal::line, 0.6f));
            y += row_h;
        }
        if (modal.rows.size() > 9) {
            d.text(d.reg, d.fs(15), {x, y + d.px(4)}, pal::faint, "and " + mini::to_string(modal.rows.size() - 9) + " more");
            y += row_h;
        }
        if (nrows) y += d.px(16);
        if (modal.pct >= 0) {
            ImVec2 a = {x, y}, b = {x + iw, y + d.px(14)};
            d.rect(a, b, pal::raised, d.px(7));
            d.rect(a, {x + iw * mini::min(1.0f, modal.pct / 100.0f), b.y}, pal::teal, d.px(7));
            y += d.px(34);
        }
        if (modal.busy) return;
        if (!modal.picks.empty()) {   // [UIT 0570] a panel per answer, in the look of the confirm question's
            for (int k = 0; k < (int)modal.picks.size(); k++) {
                const Modal::Pick &pk = modal.picks[k];
                int id = Modal::PICK + k;
                ImVec2 a = {x, y}, b = {x + iw, y + pick_h};
                bool foc = modal.focus == id;
                d.rect(a, b, foc ? alpha(pal::teal, 0.10f) : pal::bg, d.px(10));
                d.outline(a, b, foc ? pal::ring : pal::line, d.px(10), foc ? d.px(2) : d.px(1));
                float tw = iw - d.px(36);
                if (!pk.tag.empty()) {
                    ImVec2 ts = d.measure(d.semi, d.fs(13.5f), pk.tag);
                    d.text(d.semi, d.fs(13.5f), {b.x - d.px(18) - ts.x, a.y + d.px(14)}, pal::teal, pk.tag);
                    tw -= ts.x + d.px(16);
                }
                d.text_fit(d.semi, d.fs(18), {a.x + d.px(18), pk.text.empty() ? a.y + (pick_h - d.measure(d.semi, d.fs(18), "Ag").y) / 2 : a.y + d.px(11)}, foc ? pal::text : pal::body, pk.title, tw);
                d.text_fit(d.reg, d.fs(14.5f), {a.x + d.px(18), a.y + d.px(39)}, pal::dim, pk.text, iw - d.px(36));
                hit(a, b, -1, [this, id] { modal_press(id); });
                y += pick_h + pick_g;
            }
            y += d.px(10);
        }
        if (modal.ask_confirm) {   // [UIT 0270] a panel per layout: the four face buttons, the confirm one lit
            float gap = d.px(14), pw = (iw - gap) / 2;
            for (int k = 0; k < 2; k++) {
                int id = k == 0 ? 2 : 0;
                bool game = k == 1, foc = modal.focus == id;
                ImVec2 a = {x + k * (pw + gap), y}, b = {a.x + pw, y + pic_h};
                d.rect(a, b, foc ? alpha(pal::teal, 0.10f) : pal::bg, d.px(10));
                d.outline(a, b, foc ? pal::ring : pal::line, d.px(10), foc ? d.px(2) : d.px(1));
                d.text(d.semi, d.fs(17), {a.x + d.px(18), a.y + d.px(14)}, foc ? pal::text : pal::body, game ? "Follow the game" : "Standard");
                float cx = a.x + d.px(70), cy = a.y + d.px(102), o = d.px(25), rr = d.px(12);
                int okp = game ? 1 : 0, backp = game ? 0 : 1;
                const ImVec2 at[4] = {{cx, cy + o}, {cx + o, cy}, {cx - o, cy}, {cx, cy - o}};
                for (int pos = 0; pos < 4; pos++) {
                    ImU32 f = pos == okp ? pal::teal : pos == backp ? alpha(pal::gold, 0.30f) : pal::raised;
                    face_glyph(at[pos].x - rr, at[pos].y, pos, true, f, pos == okp ? pal::ink : pal::text);
                }
                static const char *kPos[] = {"south", "east", "west", "north"};
                float tx = cx + o + rr + d.px(20), tw = b.x - tx - d.px(12);
                d.text_fit(d.semi, d.fs(15), {tx, cy - d.px(30)}, pal::teal, "Confirm: " + face_name(kPos[okp]), tw);
                d.text_fit(d.reg, d.fs(14), {tx, cy - d.px(10)}, pal::dim, game ? "the right button" : "the bottom button", tw);
                d.text_fit(d.semi, d.fs(15), {tx, cy + d.px(12)}, pal::gold, "Back: " + face_name(kPos[backp]), tw);
                hit(a, b, -1, [this, id] { modal_press(id); });
            }
            y += pic_h + d.px(18);
        }
        if (bind_m) {
            double left = mini::max(0.0, modal.bind_until - now);
            float k = snap ? 0.62f : (float)(left / kBindSeconds);
            ImVec2 a = {x, y}, b = {x + iw, y + d.px(58)};
            d.rect(a, b, pal::bg, d.px(8));
            d.outline(a, b, modal.error.empty() ? pal::teal : pal::gold, d.px(8), d.px(1.5f));
            d.rect({a.x + d.px(2), b.y - d.px(5)}, {a.x + d.px(2) + (iw - d.px(4)) * k, b.y - d.px(2)}, alpha(pal::teal, 0.55f), d.px(2));
            mini::string wait = modal.bind_pad ? "Waiting for a controller button..." : "Waiting for a key...";
            float pulse = snap ? 1.0f : 0.65f + 0.35f * (float)mini::fabs(mini::fmod(now * 1.6, 2.0) - 1.0);
            ImVec2 ws = d.measure(d.semi, d.fs(20), wait);
            d.text(d.semi, d.fs(20), {x + d.px(18), y + (d.px(58) - ws.y) / 2 - d.px(1)}, alpha(pal::text, pulse), wait);
            mini::string secs = mini::to_string((int)(left + 0.999)) + " s";
            ImVec2 ss = d.measure(d.reg, d.fs(15), secs);
            d.text(d.reg, d.fs(15), {b.x - ss.x - d.px(18), y + (d.px(58) - ss.y) / 2}, pal::faint, secs);
            y += d.px(58) + d.px(12);
            d.text_fit(d.reg, d.fs(15), {x, y}, pal::dim, now_line, iw);
            y += d.px(28);
            if (!modal.error.empty()) d.text_fit(d.reg, d.fs(14.5f), {x, y}, pal::gold, modal.error, iw);
            y += d.px(26);
        }
        if (edit_m) {
            ImVec2 a = {x, y}, b = {x + iw, y + d.px(58)};
            d.rect(a, b, pal::bg, d.px(8));
            d.outline(a, b, modal.error.empty() ? pal::teal : pal::gold, d.px(8), d.px(1.5f));
            ImVec2 ts = d.measure(d.semi, d.fs(20), modal.buf.empty() ? "Ag" : modal.buf);
            float tw = mini::min(ts.x, iw - d.px(40));
            float ty = y + (d.px(58) - d.measure(d.semi, d.fs(20), "Ag").y) / 2;
            if (modal.buf.empty()) {
                mini::string ph = s ? "Default: " + display(*s, default_value(*s)) : mini::string();
                d.text_fit(d.reg, d.fs(18), {x + d.px(18), ty + d.px(1)}, pal::faint, ph, iw - d.px(40));
                tw = 0;
            } else d.text_fit(d.semi, d.fs(20), {x + d.px(18), ty}, pal::text, modal.buf, iw - d.px(40), true);
            if (snap || mini::fmod(now, 1.0) < 0.55)
                d.rect({x + d.px(19) + tw, ty + d.px(2)}, {x + d.px(21) + tw, ty + d.measure(d.semi, d.fs(20), "Ag").y - d.px(2)}, pal::teal);
            y += d.px(58) + d.px(10);
            d.text_fit(d.reg, d.fs(14.5f), {x, y}, modal.error.empty() ? pal::faint : pal::gold,
                       modal.error.empty() ? (s ? s->key : modal.hint) : modal.error, iw);
            y += d.px(26);
            if (osk) {
                y += d.px(4);
                float gw = 11 * key_w + 10 * kg, gx = x + (iw - gw) / 2;
                for (int r = 0; r < 5; r++) {
                    int cols = r == OSK_SPECIAL_ROW ? 6 : 11;
                    float kw = r == OSK_SPECIAL_ROW ? (gw - 5 * kg) / 6 : key_w;
                    for (int c = 0; c < cols; c++) {
                        ImVec2 ka = {gx + c * (kw + kg), y}, kb = {ka.x + kw, y + key_h};
                        bool foc = modal.kr == r && modal.kc == c;
                        bool lit = r == OSK_SPECIAL_ROW && c == 0 && modal.shift;
                        d.rect(ka, kb, foc ? pal::teal : lit ? pal::tealSoft : pal::raised, d.px(7));
                        mini::string lbl = r == OSK_SPECIAL_ROW ? kOskSpecial[c] : mini::string(1, (modal.shift ? kOskRowsShift : kOskRows)[r][c]);
                        ImFont *f = r == OSK_SPECIAL_ROW ? d.semi : d.reg;
                        float fs = r == OSK_SPECIAL_ROW ? d.fs(14.5f) : d.fs(18);
                        ImVec2 ls = d.measure(f, fs, lbl);
                        d.text(f, fs, {ka.x + (kw - ls.x) / 2, ka.y + (key_h - ls.y) / 2}, foc ? pal::ink : pal::body, lbl);
                        int rr = r, cc = c;
                        hit(ka, kb, -1, [this, rr, cc] { modal.kr = rr, modal.kc = cc; osk_press(); });
                    }
                    y += key_h + kg;
                }
                y += d.px(14);
            }
        }
        // buttons, right aligned, the last row at the bottom
        float by = y0 + h - pad - bh;
        for (auto &b : lay) {
            bool foc = edit_m ? (!osk && b.id == 0) : bind_m ? false : modal.focus == b.id;
            modal_button({x0 + pad + b.x, by + b.y}, bh, b.t, foc, modal.danger && b.id == 0, b.id, b.w, b.fs);
        }
    }

    // ---------------------------------------------------------------- frame
    void frame() {
        ImGuiIO &io = ImGui::GetIO();
        float W = io.DisplaySize.x, H = io.DisplaySize.y;
        d.s = mini::min(W / 1440.0f, H / 900.0f);
        d.dl = ImGui::GetBackgroundDrawList();
        hits.clear();
        modal_btns.clear();
        if (inst.on) { inst_frame(W, H); return; }   // [UIT 0433]
        pics.frame(ren, now);   // [UIT 0581]
        int cols = mini::clamp((int)((W * 0.585f - d.px(48)) / d.s / 150), 4, 9);   // boxes in a row
        if (cols != sv.cols) { sv.cols = cols; if (sv_rows_tab()) sv_refresh(); }
        x_poll();   // [UIT 0587]
        d.rect({0, 0}, {W, H}, pal::bg);
        cover(tab == TAB_PLAY ? map_night : map_page, {0, 0}, {W, H});   // [UIT 0597]
        if (tab == TAB_PLAY) play_tab(W, H);
        else if (tab == TAB_ABOUT) about_tab(W, H);
        else settings_tab(W, H);
        top_bar(W);
        footer(W, H);
        if (modal.kind != Modal::None) draw_modal(W, H);
        if (mouse_moved && modal.kind == Modal::None && drag < 0) {
            for (int k = (int)hits.size() - 1; k >= 0; k--)
                if (hovered(hits[k].a, hits[k].b)) {
                    if (hits[k].col >= 0) sv.col = hits[k].col;
                    if (hits[k].item >= 0 && hits[k].item != focus[tab]) { focus[tab] = hits[k].item; follow = false; }
                    if (hits[k].item >= 0) break;
                }
        }
        mouse_moved = false;
    }

    void click(float x, float y) {
        mx = x, my = y;
        for (int k = (int)hits.size() - 1; k >= 0; k--) {
            Hit &h = hits[k];
            if (!hovered(h.a, h.b)) continue;
            if (h.slider >= 0) {
                drag = h.slider, drag_hit = h;
                slider_set(h, x);
                return;
            }
            if (h.col >= 0) sv.col = h.col;
            if (h.item >= 0 && modal.kind == Modal::None) focus[tab] = h.item, set_sfield(false);   // [UIT 0251]
            if (h.click) {
                auto fn = h.click;     // the handler may rebuild hits
                fn();
                return;
            }
            if (h.item >= 0) return;
        }
    }

    // ---------------------------------------------------------------- input
    void push(Act a, int repeat = 0, bool fast = false) {
        Action x{a};
        x.repeat = repeat, x.fast = fast;
        actions.push_back(x);
    }

    void on_dir(int dirn, int repeat) { push((Act)(A_Up + dirn), repeat); }

    void key_down(const SDL_KeyboardEvent &k) {
        dev = Device::Keyboard;
        bool ctrl = k.mod & SDL_KMOD_CTRL, shift = k.mod & SDL_KMOD_SHIFT;
        static int rep = 0;
        rep = k.repeat ? rep + 1 : 0;
        if (modal.kind == Modal::Bind) {      // Esc cancels, Delete clears; any other key binds (keyboard dialog)
            if (k.repeat) return;
            if (k.key == SDLK_ESCAPE) push(A_Back);
            else if (k.key == SDLK_DELETE) push(A_Reset);
            else if (!modal.bind_pad) bind_key(k.scancode);
            return;
        }
        if (modal.kind == Modal::Edit) {
            switch (k.key) {
            case SDLK_RETURN: case SDLK_KP_ENTER: push(A_Done); break;
            case SDLK_ESCAPE: push(A_Back); break;
            case SDLK_BACKSPACE: push(A_Backspace); break;
            case SDLK_V: if (ctrl) push(A_Paste); break;
            default: break;
            }
            return;
        }
        if (sfield && modal.kind == Modal::None) {   // [UIT 0251] typing in the search field: letters arrive as text
            switch (k.key) {
            case SDLK_ESCAPE: if (!k.repeat) push(A_Back); return;
            case SDLK_RETURN: case SDLK_KP_ENTER: if (!k.repeat) push(A_Accept); return;
            case SDLK_DOWN: push(A_Down, rep); return;
            case SDLK_UP: push(A_Up, rep); return;
            case SDLK_LEFT: if (sosk) push(A_Left, rep); return;
            case SDLK_RIGHT: if (sosk) push(A_Right, rep); return;
            case SDLK_BACKSPACE: { Action a{A_Backspace}; a.n = ctrl ? 1 : 0; actions.push_back(a); return; }
            case SDLK_TAB: push(shift ? A_TabPrev : A_TabNext); return;
            case SDLK_PAGEUP: push(A_PagePrev); return;
            case SDLK_PAGEDOWN: push(A_PageNext); return;
            case SDLK_F5: if (!k.repeat) push(shift ? A_PlayLog : A_Play); return;
            case SDLK_V: if (ctrl) push(A_Paste); return;
            case SDLK_F: if (ctrl && !k.repeat) push(A_Search); return;
            default: if (!ctrl) return; break;   // Ctrl+S / Ctrl+Q / Ctrl+L as anywhere
            }
        }
        if (ctrl && k.key == SDLK_F && !k.repeat) { push(A_Search); return; }   // [UIT 0251]
        if (ctrl) {
            if (k.key == SDLK_L && !k.repeat) push(A_PlayLog);
            if (k.key == SDLK_S && !k.repeat && sv_is_open()) { if (modal.kind == Modal::None) sv_save_now(); }   // [UIT 0581] the save that is open
            else if (k.key == SDLK_S) { save_at = 0; save_now(); flash("Saved"); }
            if (k.key == SDLK_Q && !sv_ask_quit()) quit = true;
            if (k.key == SDLK_UP) push(A_ModUp, rep);      // Mods tab: move the focused mod up / down the load order
            if (k.key == SDLK_DOWN) push(A_ModDown, rep);
            return;
        }
        switch (k.key) {
        case SDLK_UP: push(A_Up, rep, shift); break;
        case SDLK_DOWN: push(A_Down, rep, shift); break;
        case SDLK_LEFT: push(A_Left, rep, shift); break;
        case SDLK_RIGHT: push(A_Right, rep, shift); break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: if (!k.repeat) push(A_Accept); break;
        case SDLK_ESCAPE: if (!k.repeat) push(A_Back); break;
        case SDLK_BACKSPACE: case SDLK_DELETE: if (!k.repeat) push(A_Reset); break;
        case SDLK_TAB: push(shift ? A_TabPrev : A_TabNext); break;
        case SDLK_Q: push(A_TabPrev); break;
        case SDLK_E: push(A_TabNext); break;
        case SDLK_PAGEUP: push(A_PagePrev); break;
        case SDLK_PAGEDOWN: push(A_PageNext); break;
        case SDLK_HOME: push(A_Home); break;
        case SDLK_END: push(A_End); break;
        case SDLK_F5: if (!k.repeat) push(shift ? A_PlayLog : A_Play); break;
        case SDLK_M: if (!k.repeat) push(A_Grab); break;   // Mods tab: pick the focused mod up, as Y on a controller
        case SDLK_SLASH: case SDLK_KP_DIVIDE: if (!k.repeat) { eat_slash = 3; push(A_Search); } break;   // [UIT 0251]
        default:
            if (k.key >= SDLK_1 && k.key <= SDLK_9 && !k.repeat) { Action a{A_JumpTab}; a.n = (int)(k.key - SDLK_1); actions.push_back(a); }
            break;
        }
    }

    void text_input(const char *t) {
        if (modal.kind == Modal::Edit) { Action a{A_Char}; a.ch = t; actions.push_back(a); }
        else if (modal.kind == Modal::None && sfield) {   // [UIT 0251] the search field
            if (eat_slash && !strcmp(t, "/")) eat_slash = 0;   // the '/' that opened it
            else { Action a{A_Char}; a.ch = t; actions.push_back(a); }
        }
    }

    void pad_button(int b, bool down) {
        int dirn = b == SDL_GAMEPAD_BUTTON_DPAD_UP ? 0 : b == SDL_GAMEPAD_BUTTON_DPAD_DOWN ? 1 : b == SDL_GAMEPAD_BUTTON_DPAD_LEFT ? 2
                 : b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT ? 3 : -1;
        if (!down) {
            if (dirn >= 0 && held == dirn) held = -1;
            if (b == SDL_GAMEPAD_BUTTON_LEFT_STICK) sv_l3(false);   // [UIT 0588]
            if (b == SDL_GAMEPAD_BUTTON_WEST || b == SDL_GAMEPAD_BUTTON_NORTH) animheld = 0;
            return;
        }
        dev = Device::Gamepad;
        if (modal.kind == Modal::Bind) {      // controller dialog: every button binds; keyboard dialog: B cancels, X clears
            if (modal.bind_pad) bind_pad_button(b);
            else if (b == back_button()) push(A_Back);
            else if (b == SDL_GAMEPAD_BUTTON_WEST) push(A_Reset);
            return;
        }
        if (dirn >= 0) {
            held = dirn, held_count = 0, held_next = now + 0.38;
            on_dir(dirn, 0);
            return;
        }
        if (modal.ask_confirm && (b == SDL_GAMEPAD_BUTTON_SOUTH || b == SDL_GAMEPAD_BUTTON_EAST)) {
            modal_press(b == SDL_GAMEPAD_BUTTON_SOUTH ? 2 : 0);   // [UIT 0270] the first-run question: the button that should confirm
            return;
        }
        bool edit_m = modal.kind == Modal::Edit;
        if (b == ok_button()) { push(A_Accept); return; }   // [UIT 0270] south or east, by Game > Controller > Confirm button (menus)
        if (b == back_button()) { push(A_Back); return; }
        if (b == SDL_GAMEPAD_BUTTON_WEST || b == SDL_GAMEPAD_BUTTON_NORTH) anim_hold(b == SDL_GAMEPAD_BUTTON_NORTH ? 1 : -1);   // [UIT 0594]
        switch (b) {
        case SDL_GAMEPAD_BUTTON_WEST: push(A_Reset); break;
        case SDL_GAMEPAD_BUTTON_NORTH: push(edit_m || sosk ? A_Shift : A_Grab); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: if (!edit_m && !sosk) push(A_TabPrev); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: if (!edit_m && !sosk) push(A_TabNext); break;
        case SDL_GAMEPAD_BUTTON_START: push(edit_m || sosk ? A_Done : A_Play); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK:   // [UIT 0582]
            if (x_map_shown()) { x_zoom(xp.zoom > 11 ? 0.0001f : 2); sv_refresh(); }
            else if (sv_model_shown() && svshown == M_Armor) sv_link_toggle();
            break;
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: sv_l3(true); break;   // [UIT 0588]
        case SDL_GAMEPAD_BUTTON_BACK: if (modal.kind == Modal::None) push(A_Search); break;   // [UIT 0251] View: search
        default: break;
        }
    }

    // The connected controller names the bindings ("B" on Xbox, "Circle" on PlayStation); a script's padtype: wins.
    bool pad_type_forced = false;
    void pad_seen(mini::vector<SDL_Gamepad *> &pads) {
        if (!pad_type_forced) pad_connected = !pads.empty();
        if (pad_type_forced || pads.empty()) return;
        switch (SDL_GetGamepadType(pads[0])) {
        case SDL_GAMEPAD_TYPE_XBOX360: case SDL_GAMEPAD_TYPE_XBOXONE: pad_family = PadFamily::Xbox; break;
        case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: pad_family = PadFamily::PlayStation; break;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: pad_family = PadFamily::Nintendo; break;
        default: pad_family = PadFamily::Generic; break;
        }
    }

    void pad_repeat(mini::vector<SDL_Gamepad *> &pads) {
        anim_held();
        // left stick as a d-pad
        int sd = -1;
        for (auto *p : pads) {
            float x = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f, y = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
            if (sd < 0) sv_stick(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f, SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f);   // [UIT 0582]
            float th = stick_dir >= 0 ? 0.42f : 0.55f;     // a little hysteresis
            if (mini::fabs(y) > mini::fabs(x) && mini::fabs(y) > th) sd = y < 0 ? 0 : 1;
            else if (mini::fabs(x) > th) sd = x < 0 ? 2 : 3;
            if (sd >= 0) break;
        }
        if (sd != stick_dir) {
            if (stick_dir >= 0 && held == stick_dir + 10) held = -1;
            stick_dir = sd;
            if (sd >= 0) {
                dev = Device::Gamepad;
                held = sd + 10, held_count = 0, held_next = now + 0.38;
                on_dir(sd, 0);
            }
        }
        if (held >= 0 && now >= held_next) {
            held_count++;
            on_dir(held % 10, held_count);
            held_next = now + (held_count < 8 ? 0.085 : held_count < 20 ? 0.055 : 0.035);
        }
    }

    void pad_axis(int axis, float v) {
        if (axis != SDL_GAMEPAD_AXIS_LEFT_TRIGGER && axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return;
        int k = axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
        if (!trig_down[k] && v > 0.5f) {
            trig_down[k] = true;
            dev = Device::Gamepad;
            if (modal.kind == Modal::Bind && modal.bind_pad) bind_apply(k ? "righttrigger" : "lefttrigger");
            else if (modal.kind == Modal::None && !sosk) push(k ? A_PageNext : A_PagePrev);
        } else if (trig_down[k] && v < 0.25f) trig_down[k] = false;
    }

    void run_actions() {
        mini::vector<Action> todo;
        todo.swap(actions);
        for (auto &a : todo) {
            switch (a.a) {
            case A_Up: case A_Down: case A_Home: case A_End: case A_PagePrev: case A_PageNext:
            case A_TabPrev: case A_TabNext: case A_JumpTab: follow = true; break;
            default: break;
            }
            handle(a);
            if (quit) break;
        }
    }

    // ---------------------------------------------------------------- scripted runs (screenshots, smoke tests)
    // --script "pad;tab:1;down:2;right;accept;back;reset;page;type:abc;jump:TOTK_FPS;mouse:x,y;click;wait:3;shot:a.png;quit"
    // Test steps (tools/test_launcher.py): press:recommend|reset|play|playlog|folder (a Play-tab button), ok / cancel /
    // alt (a dialog button), each (every setting: right, right, left, reset), save (write ultrainstincttears.cfg now), reload
    // (read it again), check:KEY=VALUE (log "script: check ... FAILED" unless the file's value is VALUE, "-" = absent).
    mini::vector<mini::string> cmds;
    size_t cmd_i = 0;
    int cmd_wait = 0;
    mini::string shot_path;

    void script_step() {
        if (cmd_wait > 0) { cmd_wait--; return; }
        if (cmd_i >= cmds.size()) return;
        mini::string c = cmds[cmd_i++], arg;
        size_t colon = c.find(':');
        if (colon != mini::string::npos) arg = c.substr(colon + 1), c = c.substr(0, colon);
        int n = arg.empty() ? 1 : atoi(arg.c_str());
        auto rep = [&](Act a) { for (int k = 0; k < n; k++) { push(a); run_actions(); } };
        if (inst.on && c.size() > 1 && c[0] == 'i' && inst_script(c, arg)) return;   // [UIT 0433]
        if (c == "pad") dev = Device::Gamepad;
        else if (c == "kbm") dev = Device::Keyboard;
        else if (c == "tab") switch_tab(n);
        else if (c == "up") rep(A_Up);
        else if (c == "down") rep(A_Down);
        else if (c == "left") rep(A_Left);
        else if (c == "right") rep(A_Right);
        else if (c == "accept") rep(A_Accept);
        else if (c == "back") rep(A_Back);
        else if (c == "reset") rep(A_Reset);
        else if (c == "page") rep(A_PageNext);
        else if (c == "shift") rep(A_Shift);
        else if (c == "play") rep(A_Play);
        else if (c == "type") { for (char ch : arg) { Action a{A_Char}; a.ch = mini::string(1, ch); actions.push_back(a); } run_actions(); }
        else if (c == "done") rep(A_Done);
        else if (c == "jump") { int i = idx(arg.c_str()); if (i >= 0) jump_to(i); follow = true; }
        else if (c == "mouse") {
            float x = 0, y = 0;
            sscanf(arg.c_str(), "%f,%f", &x, &y);
            mx = x, my = y, mouse_moved = true, dev = Device::Keyboard;
        } else if (c == "click") click(mx, my);
        else if (c == "wait") cmd_wait = n;
        else if (c == "playing") {   // [UIT 0588] playing:N,SECONDS: animation N of the model, that far in
            float t = 0;
            sscanf(arg.c_str(), "%d,%f", &sv.anim, &t);
            sv.played = t;
        }
        else if (c == "view") sv_view(n);
        else if (c == "extra") { if (tab == TAB_EXTRA) x_go(n); }   // [UIT 0587] 0 map, 1 museum, 2 builds
        else if (c == "map") {   // map:LAYER,MARKS,X,Z,ZOOM
            sscanf(arg.c_str(), "%d,%d,%f,%f,%f", &xp.layer, &xp.marks, &xp.cx, &xp.cz, &xp.zoom);
            sv_refresh();
        } else if (c == "walk") xp.shot_t = atof(arg.c_str());
        else if (c == "kinds") { for (int i = 0; i < 32; i++) xp.shown[i] = n >> i & 1; sv_refresh(); }
        else if (c == "stick") {   // [UIT 0590] stick:X,Y,SECONDS: the right stick held like that
            float x = 0, y = 0, s = 0;
            sscanf(arg.c_str(), "%f,%f,%f", &x, &y, &s);
            double was = dt;
            dt = 1 / 60.0;
            for (int k = 0; k < (int)(s * 60 + 0.5f); k++) sv_stick(x, y);
            dt = was;
        } else if (c == "checkview") {   // checkview:yaw|pitch|height|zoom|anim>N or <N
            size_t o = arg.find('>');
            bool more = o != mini::string::npos;
            if (!more) o = arg.find('<');
            mini::string what = arg.substr(0, o);
            float v = what == "yaw" ? sv.view.yaw : what == "pitch" ? sv.view.pitch : what == "height" ? sv.view.height : what == "zoom" ? sv.view.zoom : what == "anim" ? (float)sv.anim : what == "mapx" ? xp.cx : 0, w = (float)atof(arg.c_str() + o + 1);
            SDL_Log("script: check view %s %s (have %.3f)", arg.c_str(), (more ? v > w : v < w) ? "ok" : "FAILED", v);
        }
        else if (c == "animate") sv.clock = atof(arg.c_str());   // [UIT 0584] seconds into the armor viewer's animation
        else if (c == "turn") sv.view.yaw = atoi(arg.c_str()) / 57.3f;   // [UIT 0582] degrees
        else if (c == "checkarmor") {   // [UIT 0582] checkarmor:0 off, 1 loading, 2 shown, 3 no model
            int have = (int)armor.state();
            SDL_Log("script: check armor %d %s (have %d)", n, have == n ? "ok" : "FAILED", have);
        }
        else if (c == "pics") { if (!pics.settled() || !armor.settled()) cmd_i--; }   // [UIT 0581] until the pictures asked for are there
        else if (c == "shot") shot_path = arg;
        // bindings: bind:KEY opens the dialog for setting KEY; presskey:J / presspad:south / presstrig:right send a press
        // (as from the keyboard / controller); padtype:xbox|ps|nintendo|generic names the controller
        else if (c == "bind") { int i = idx(arg.c_str()); if (i >= 0) { jump_to(i); open_bind(i); } else SDL_Log("script: check bind %s FAILED (no such setting)", arg.c_str()); }
        else if (c == "presskey") {
            SDL_Scancode sc = SDL_GetScancodeFromName(arg.c_str());
            int k = uit_key_find(arg.c_str(), arg.size());
            if (k >= 0) sc = kUitKeys[k].sc;
            if (modal.kind != Modal::Bind) SDL_Log("script: check presskey %s FAILED (no bind dialog)", arg.c_str());
            else if (sc == SDL_SCANCODE_ESCAPE) bind_cancel("Cancelled");
            else if (sc == SDL_SCANCODE_DELETE) bind_clear();
            else if (!modal.bind_pad) bind_key(sc);
        } else if (c == "pressmouse") {   // [UIT 0454] pressmouse:1..5 (left, middle, right, back, forward) in the key dialog
            if (modal.kind != Modal::Bind || modal.bind_pad) SDL_Log("script: check pressmouse %s FAILED (no key dialog)", arg.c_str());
            else bind_mouse(atoi(arg.c_str()), true);
        } else if (c == "presspad") {
            int p = uit_pad_find(arg.c_str(), arg.size());
            if (p < 0 || modal.kind != Modal::Bind) SDL_Log("script: check presspad %s FAILED", arg.c_str());
            else if (kUitPadInputs[p].button >= 0) pad_button(kUitPadInputs[p].button, true), pad_button(kUitPadInputs[p].button, false);
            else pad_axis(kUitPadInputs[p].axis, 0.0f), pad_axis(kUitPadInputs[p].axis, 1.0f), pad_axis(kUitPadInputs[p].axis, 0.0f);
            run_actions();
        } else if (c == "padtype") {
            pad_type_forced = true;
            pad_connected = arg != "none";
            pad_family = arg == "xbox" ? PadFamily::Xbox : arg == "ps" ? PadFamily::PlayStation : arg == "nintendo" ? PadFamily::Nintendo : PadFamily::Generic;
        }
        else if (c == "quit") quit = true;
        // [UIT 0304] gamerunning:1|0 (as if the game were running, nothing is started); checkapplies:KEY=live|restart|setup|launcher;
        // checkflash:TEXT / checknoflash:TEXT (the last message contains TEXT / does not)
        // [UIT 0389] checkrebuild:N (settings waiting for a rebuild), checknotice:1|0 (the line at the bottom shown),
        // loadbuilt (data/built-settings.txt read again, as after a rebuild)
        // [UIT 0466] checkfit: every button of the open dialog lies inside the dialog (drawn in the last frame)
        else if (c == "checkfit") {
            int out = 0;
            for (const Hit &h : modal_btns)
                out += h.a.x < modal_box_a.x - 0.5f || h.b.x > modal_box_b.x + 0.5f || h.a.y < modal_box_a.y - 0.5f || h.b.y > modal_box_b.y + 0.5f;
            SDL_Log("script: check fit %s (%d buttons, %d outside the dialog)", modal_btns.empty() || out ? "FAILED" : "ok", (int)modal_btns.size(), out);
        }
        else if (c == "checkrebuild") {
            int have = (int)rebuild_changes().size();
            SDL_Log("script: check rebuild %s %s (have %d: %s)", arg.c_str(), have == n ? "ok" : "FAILED", have, rebuild_sig().c_str());
        } else if (c == "checknotice") {
            bool have = !rebuild_line().empty();
            SDL_Log("script: check notice %s %s", arg.c_str(), have == (n != 0) ? "ok" : "FAILED");
        } else if (c == "loadbuilt") load_built();
        else if (c == "gamerunning") { running = fake_running = n != 0; if (!running) last_run.clear(); else last_run = "Running"; }
        else if (c == "checkapplies") {
            size_t eq = arg.find('=');
            int i = idx(arg.substr(0, eq).c_str());
            mini::string have = i < 0 ? mini::string("(no such setting)") : S[i].applies == Applies::Live ? "live" : S[i].applies == Applies::Setup ? "setup"
                              : S[i].applies == Applies::Launcher ? "launcher" : "restart";
            mini::string want = eq == mini::string::npos ? mini::string() : arg.substr(eq + 1);
            SDL_Log("script: check applies %s %s (have %s)", arg.c_str(), have == want ? "ok" : "FAILED", have.c_str());
        } else if (c == "checkflash" || c == "checknoflash") {   // checknoflash:TEXT: the last message does not contain TEXT
            bool has = toast.find(arg) != mini::string::npos;
            SDL_Log("script: check %s %s %s (have %s)", c.c_str() + 5, arg.c_str(), has == (c == "checkflash") ? "ok" : "FAILED", toast.c_str());
        }
        // [UIT 0270] firstrun (open the which-button-confirms question if TOTK_UI_CONFIRM is not set, as on the first open);
        // padbtn:south|east|west|north (by position; a / b / x / y are the same positions)
        else if (c == "firstsetup") { if (confirm_unasked()) { setup_after_confirm = true; ask_confirm_layout(); } else setup_ask(0); }   // [UIT 0570] the whole first start
        else if (c == "gpu") { gpu.name = arg; gpu.nvidia = arg.rfind("NVIDIA", 0) == 0; gpu.rtx = arg.find("RTX") != mini::string::npos; }
        else if (c == "pick") modal_press(Modal::PICK + atoi(arg.c_str()));
        else if (c == "firstrun") { if (confirm_unasked()) ask_confirm_layout(); else SDL_Log("script: firstrun: already chosen"); }
        // [UIT 0270] checkbuttons:OK/BACK, the confirm and back buttons' names as the hints show them (e.g. A/B, B/A, Cross/Circle);
        // nodialog: no dialog is open
        else if (c == "checkbuttons") {
            mini::string have = ok_name() + "/" + back_name();
            SDL_Log("script: check buttons %s %s (have %s)", arg.c_str(), have == arg ? "ok" : "FAILED", have.c_str());
        } else if (c == "nodialog") {
            if (modal.kind != Modal::None) SDL_Log("script: check nodialog FAILED (dialog: %s)", modal.title.c_str());
        }
        // [UIT 0251] search: search:WORDS (set this tab's search), key:NAME (a key press as from the keyboard, e.g. ctrl+f,
        // /, Escape, Return, Down, ctrl+Backspace; "/" also sends its text), text:abc (typed text), padbtn:view|a|b|x|y|start|
        // up|down|left|right|lb|rb (a controller button), checkrows:K1,K2 (the listed settings in order, mod:NAME for mods),
        // checkcount:N (matches here), checkfocus:KEY|search|osk|group:GID|button:LABEL|mod:NAME|note, checkopen:GID=0|1,
        // checkquery:TEXT ("-" = empty), checktab:N
        else if (c == "search") { search_set(arg); run_actions(); }
        else if (c == "key") {
            SDL_KeyboardEvent k{};
            k.type = SDL_EVENT_KEY_DOWN, k.down = true;
            mini::string nm = arg;
            for (;;) {
                if (nm.substr(0, 5) == "ctrl+") k.mod |= SDL_KMOD_LCTRL, nm = nm.substr(5);
                else if (nm.substr(0, 6) == "shift+") k.mod |= SDL_KMOD_LSHIFT, nm = nm.substr(6);
                else break;
            }
            k.key = SDL_GetKeyFromName(nm.c_str());
            if (k.key == SDLK_UNKNOWN) SDL_Log("script: check key %s FAILED (unknown key)", arg.c_str());
            else {
                key_down(k);
                if (nm == "/" && !k.mod) text_input("/");
                run_actions();
            }
        } else if (c == "text") { for (char ch : arg) { char t[2] = {ch, 0}; text_input(t); } run_actions(); }
        else if (c == "padbtn" || c == "paddown" || c == "padup") {   // [UIT 0594] paddown / padup: held in between
            static const char *names[] = {"a", "b", "x", "y", "view", "start", "lb", "rb", "up", "down", "left", "right",
                                          "south", "east", "west", "north", "rs", "ls"};
            static const int btns[] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
                                       SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
                                       SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
                                       SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_SOUTH,
                                       SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
                                       SDL_GAMEPAD_BUTTON_LEFT_STICK};
            int b = -1;
            for (int k = 0; k < (int)(sizeof names / sizeof *names); k++) if (arg == names[k]) b = btns[k];
            if (b < 0) SDL_Log("script: check padbtn %s FAILED (unknown button)", arg.c_str());
            else { if (c != "padup") pad_button(b, true); if (c != "paddown") pad_button(b, false); run_actions(); }
        } else if (c == "checkrows") {
            mini::string have;
            for (auto &it : items) {
                if (it.kind == Item::Row) have += (have.empty() ? "" : ",") + S[it.idx].key;
                else if (it.kind == Item::Mod) have += mini::string(have.empty() ? "mod:" : ",mod:") + mods.mods[it.idx].name;
            }
            if (have.empty()) have = "-";
            SDL_Log("script: check rows %s %s (have %s)", arg.c_str(), have == arg ? "ok" : "FAILED", have.c_str());
        } else if (c == "checkcount") {
            SDL_Log("script: check count %d %s (have %d)", n, smatch == n ? "ok" : "FAILED", smatch);
        } else if (c == "checkquery") {
            mini::string have = query[tab].empty() ? mini::string("-") : query[tab];
            SDL_Log("script: check query %s %s (have %s)", arg.c_str(), have == arg ? "ok" : "FAILED", have.c_str());
        } else if (c == "savefocus") {   // [UIT 0475] savefocus:KEY: focus that row of the Saves tab (slot:0, cat:2, rupees, save ...)
            bool found = sv_rows_tab() && sv_focus(arg);
            follow = true;
            SDL_Log("script: savefocus %s %s", arg.c_str(), found ? "ok" : "FAILED");
        } else if (c == "checksave") {   // checksave:page=N|slots=N|dirty=0|1|rupees=N|rows=N (rows on this page)
            size_t eq = arg.find('=');
            mini::string what = arg.substr(0, eq);
            long long want = atoll(arg.c_str() + eq + 1), have = -1;
            if (what == "page") have = (int)sv.page;
            else if (what == "slots") have = (long long)sv.slots.size();
            else if (what == "dirty") have = sv.dirty ? 1 : 0;
            else if (what == "rupees") have = sv.stats.rupees;
            else if (what == "section") have = sv_sec();
            else if (what == "cells") have = (long long)svcells.size();   // [UIT 0581] boxes on this page
            else if (what == "rows") have = (long long)svrows.size();
            SDL_Log("script: check save %s %s (have %lld)", arg.c_str(), have == want ? "ok" : "FAILED", have);
        } else if (c == "checkdyed") {   // [UIT 0581] checkdyed:DYE=N: armor pieces with this dye
            size_t eq = arg.find('=');
            int have = 0, want = atoi(arg.c_str() + eq + 1);
            for (const save::Entry &e : sv.pouch[save::C_ARMOR].items) have += arg.substr(0, eq) == sv_dye_of(e);
            SDL_Log("script: check dyed %s %s (have %d)", arg.c_str(), have == want ? "ok" : "FAILED", have);
        } else if (c == "checktab") {
            SDL_Log("script: check tab %d %s (have %d)", n, tab == n ? "ok" : "FAILED", tab);
        } else if (c == "stage") {   // [UIT 0598] the Armor page as with the game's models (1), without them (0)
            sv.force = n != 0;
        } else if (c == "checkdock") {   // checkdock:N: what of the panel under Link has the focus, "-" none
            mini::string have = sv_docked() ? num(sv.dk) : mini::string("-");
            SDL_Log("script: check dock %s %s (have %s)", arg.c_str(), have == arg ? "ok" : "FAILED", have.c_str());
        } else if (c == "checkpick") {   // [UIT 0598] the setting being changed with a controller, "-" none
            mini::string have = pick >= 0 && picking(pick) ? S[pick].key : mini::string("-");
            SDL_Log("script: check pick %s %s (have %s)", arg.c_str(), have == arg ? "ok" : "FAILED", have.c_str());
        } else if (c == "checkopen") {
            size_t eq = arg.find('=');
            mini::string g = arg.substr(0, eq);
            int want = eq == mini::string::npos ? 1 : atoi(arg.c_str() + eq + 1), have = expanded.count(g) ? 1 : 0;
            SDL_Log("script: check open %s %s (have %d)", arg.c_str(), have == want ? "ok" : "FAILED", have);
        } else if (c == "checkfocus") {
            mini::string have = "-";
            if (sosk) have = "osk";
            else if (sfield) have = "search";
            else if (rail_on()) {   // [UIT 0598] rail:<page>/<part>
                int k = rail_cur();
                have = mini::string("rail:") + kTabNames[tab] + (k < 0 ? mini::string() : "/" + (items[k].kind == Item::Heading ? items[k].label : group_label(items[k].gid)));
            } else if (!items.empty()) {
                Item &it = items[focus[tab]];
                if (it.kind == Item::Row) have = S[it.idx].key;
                else if (it.kind == Item::Group) have = "group:" + it.gid;
                else if (it.kind == Item::Mod) have = mini::string("mod:") + mods.mods[it.idx].name;
                else if (it.kind == Item::Button) have = "button:" + (it.idx == B_SearchIn ? it.label : num(it.idx));
                else if (it.kind == Item::Note) have = "note";
                else if (it.kind == Item::Heading) have = "heading";
            }
            SDL_Log("script: check focus %s %s (have %s)", arg.c_str(), have == arg ? "ok" : "FAILED", have.c_str());
        }
        else if (c == "pickzip") { if (!pick_mu) pick_mu = SDL_CreateMutex(); SDL_LockMutex(pick_mu); picked.clear(); picked.push_back(arg); pick_kind = P_Update; picked_ready = true; SDL_UnlockMutex(pick_mu); poll_task(); }
        // mods (0059): mods (scan again), pickmod:a|b (as if picked in the dialog), drop:path (one dropped file or folder),
        // checkmods:A+,B- (the load order, + on / - off), focusmod:NAME, grab / modup / moddown, checkinbox:N, checknew:NAME=N,
        // checkbefore:A,B (what Disable Mods remembers, "-" none), checkcheats:ON/REMEMBERED (the cheats, "-" none), checkplaced:NAME=game/path (what uit-placed.txt says; "" = none, "-" = no such mod)
        else if (c == "mods") mods_reload();
        else if (c == "pickmod" || c == "drop") {
            mini::vector<mini::string> l;
            mini::string cur;
            for (char ch : arg + "|") { if (ch == '|') { if (!cur.empty()) l.push_back(cur); cur.clear(); } else cur += ch; }
            if (c == "drop") { for (auto &x : l) dropped.push_back(x); drop_done(); }
            else {
                if (!pick_mu) pick_mu = SDL_CreateMutex();
                SDL_LockMutex(pick_mu); picked = l; pick_kind = P_Mod; picked_ready = true; SDL_UnlockMutex(pick_mu);
                poll_task();
            }
        } else if (c == "checkmods") {
            mini::string got;
            for (int k = 0; k < mods.nmods; k++) got += mini::string(k ? "," : "") + mods.mods[k].name + (mods.mods[k].enabled ? "+" : "-");
            SDL_Log("script: check mods %s %s (have %s)", arg.c_str(), got == arg ? "ok" : "FAILED", got.c_str());
        } else if (c == "checknew") {   // checknew:NAME=N: how many of that mod's files the game does not have
            size_t eq = arg.find('=');
            mini::string nm = eq == mini::string::npos ? arg : arg.substr(0, eq);
            int want = eq == mini::string::npos ? 0 : SDL_atoi(arg.c_str() + eq + 1), have = -1;
            for (int k = 0; k < mods.nmods; k++) if (nm == mods.mods[k].name) have = mods.mods[k].nnew;
            SDL_Log("script: check new %s %s (have %d)", arg.c_str(), have == want ? "ok" : "FAILED", have);
        } else if (c == "checkbefore") {   // checkbefore:A,B: the mods Disable Mods remembers ("-" = none)
            mini::string have;
            for (auto &q : mods_before_disable()) have += (have.empty() ? "" : ",") + q;
            if (have.empty()) have = "-";
            SDL_Log("script: check before %s %s (have %s)", arg.c_str(), have == arg ? "ok" : "FAILED", have.c_str());
        } else if (c == "checkcheats") {   // [UIT 0175] checkcheats:ON/REMEMBERED, e.g. TOTK_CHEAT_AMIIBO/- ("-" = none)
            mini::string on, rem;
            for (auto &q : cheats_on_now()) on += (on.empty() ? "" : ",") + q;
            for (auto &q : cheats_before_disable()) rem += (rem.empty() ? "" : ",") + q;
            mini::string have = (on.empty() ? mini::string("-") : on) + "/" + (rem.empty() ? mini::string("-") : rem);
            SDL_Log("script: check cheats %s %s (have %s)", arg.c_str(), have == arg ? "ok" : "FAILED", have.c_str());
        } else if (c == "checkplaced") {   // checkplaced:NAME=game/path: the mod's details show it placed there
            size_t eq = arg.find('=');
            mini::string nm = eq == mini::string::npos ? arg : arg.substr(0, eq), want = eq == mini::string::npos ? mini::string() : arg.substr(eq + 1), have = "-";
            for (int k = 0; k < mods.nmods && k < (int)mods_placed.size(); k++) if (nm == mods.mods[k].name) have = mods_placed[k];
            while (!have.empty() && (have.back() == '\n' || have.back() == '\r')) have.pop_back();
            SDL_Log("script: check placed %s %s (have %s)", arg.c_str(), have == want ? "ok" : "FAILED", have.c_str());
        } else if (c == "checkinbox") {
            SDL_Log("script: check inbox %d %s (have %d)", n, (int)inbox.size() == n ? "ok" : "FAILED", (int)inbox.size());
        } else if (c == "focusmod") {
            bool f = false;
            for (size_t k = 0; k < items.size(); k++)
                if (items[k].kind == Item::Mod && arg == mods.mods[items[k].idx].name) focus[tab] = (int)k, follow = true, f = true;
            if (!f) SDL_Log("script: check focusmod %s FAILED (not listed)", arg.c_str());
        }
        else if (c == "grab") rep(A_Grab);
        else if (c == "modup") rep(A_ModUp);
        else if (c == "moddown") rep(A_ModDown);
        // [UIT 0320] startupcheck[:SECONDS] (arm the start-up update check as the launcher does at start, default at once);
        // relaunch (as after --relaunch); waitcheck (until it has answered, 30 s at most, or is waiting for the game);
        // checkbadge:1|0 (the dot on About / the line at the bottom); checkucheck:off|armed|asking|done
        else if (c == "startupcheck") startup_check(arg.empty() ? 0.0 : atof(arg.c_str()));
        else if (c == "relaunch") relaunched = true;
        else if (c == "waitcheck") {
            for (int k = 0; k < 1500 && (ucheck_state == UC_Asking || (ucheck_state == UC_Armed && !running)); k++) {
                SDL_Delay(20); now = SDL_GetTicksNS() / 1e9; ucheck_poll();
            }
            if (ucheck_state == UC_Asking) SDL_Log("script: check waitcheck FAILED (still asking)");
        } else if (c == "checkbadge") {
            SDL_Log("script: check badge %d %s (have %d, %s)", n, update_avail == (n != 0) ? "ok" : "FAILED", update_avail ? 1 : 0, avail_tag.c_str());
        } else if (c == "checkucheck") {
            static const char *st[] = {"off", "armed", "asking", "done"};
            SDL_Log("script: check ucheck %s %s (have %s)", arg.c_str(), arg == st[ucheck_state] ? "ok" : "FAILED", st[ucheck_state]);
        }
        else if (c == "waittask") {   // until the helper is done (a minute at most)
            for (int k = 0; k < 3000 && task_kind != T_None; k++) { SDL_Delay(20); now = SDL_GetTicksNS() / 1e9; poll_task(); }
            if (task_kind != T_None) SDL_Log("script: check waittask FAILED (still running)");
        }
        // [UIT 0431] sleep:S (S seconds of real time while the helper runs, for screenshots of its dialog);
        // busyhas:TEXT / busynot:TEXT (the busy dialog's text as shown, without the log, contains / lacks TEXT)
        else if (c == "sleep") {
            double until = SDL_GetTicksNS() / 1e9 + atof(arg.c_str());
            while (SDL_GetTicksNS() / 1e9 < until && task_kind != T_None) {
                SDL_Delay(20);
                double t = SDL_GetTicksNS() / 1e9;
                dt = t - now, now = t;
                poll_task();
            }
        } else if (c == "busyhas") {
            mini::string have = busy_text();
            if (have.find(arg) == mini::string::npos) SDL_Log("script: check busyhas %s FAILED (have %s)", arg.c_str(), have.c_str());
        } else if (c == "busynot") {   // [UIT 0378] busynot:TEXT: no line of the busy dialog contains TEXT
            mini::string have = busy_text();
            if (have.find(arg) != mini::string::npos) SDL_Log("script: check busynot %s FAILED (have %s)", arg.c_str(), have.c_str());
        } else if (c == "title") {
            if (modal.title != arg) SDL_Log("script: check title %s FAILED (dialog: %s)", arg.c_str(), modal.kind == Modal::None ? "none" : modal.title.c_str());
        }
        else if (c == "bodyhas") {   // [UIT 0281] bodyhas:TEXT: the open dialog's text contains TEXT
            if (modal_text().find(arg) == mini::string::npos) SDL_Log("script: check bodyhas %s FAILED (body: %s)", arg.c_str(), modal_text().substr(0, 300).c_str());
        } else if (c == "rowhas") {   // rowhas:NAME=TEXT: the dialog has a row NAME whose value contains TEXT
            size_t eq = arg.find('=');
            mini::string nm = arg.substr(0, eq), want = eq == mini::string::npos ? mini::string() : arg.substr(eq + 1), have = "(no such row)";
            for (auto &r : modal.rows) if (r.first == nm) have = r.second;
            if (have.find(want) == mini::string::npos || have == "(no such row)") SDL_Log("script: check rowhas %s FAILED (have %s)", arg.c_str(), have.c_str());
        }
        else if (c == "press") {
            static const char *names[] = {"play", "playlog", "recommend", "reset", "folder", "cfg", "logs", "quit", "-", "update", "report",
                                           "modfile", "modfolder", "inbox", "allon", "alloff", "modsfolder", "pgo", "bench", "backups", "rebuild"};
            for (int b = 0; b < (int)(sizeof names / sizeof *names); b++)
                if (arg == names[b]) press_button(b);
        } else if (c == "ok" || c == "cancel" || c == "alt") {
            if (modal.kind == Modal::None) SDL_Log("script: check %s FAILED (no dialog open)", c.c_str());
            else modal_press(c == "ok" ? 0 : c == "cancel" ? 1 : 2);
        } else if (c == "each") {
            for (int i = 0; i < (int)S.size(); i++) {
                if (S[i].type == Type::Text) continue;
                jump_to(i);
                for (Act a : {A_Right, A_Right, A_Left, A_Reset}) {
                    push(a);
                    run_actions();
                    if (modal.kind != Modal::None) close_modal();
                }
            }
        } else if (c == "save") {
            save_at = 0;
            save_now();
        } else if (c == "reload") {
            if (save_at >= 0) { save_at = 0; save_now(); }
            cfg.load(cfg.path);
        } else if (c == "check") {
            size_t eq = arg.find('=');
            mini::string k = arg.substr(0, eq), want = eq == mini::string::npos ? "-" : arg.substr(eq + 1);
            CfgFile f;
            if (save_at >= 0) { save_at = 0; save_now(); }
            f.load(cfg.path);
            auto got = f.get(k);
            mini::string g = got ? *got : mini::string("-");
            SDL_Log("script: check %s=%s %s (file has %s)", k.c_str(), want.c_str(), g == want ? "ok" : "FAILED", g.c_str());
        }
        else SDL_Log("script: unknown command %s", c.c_str());
        if (c != "wait" && c != "shot") cmd_wait = 1;   // let one frame settle after each step
    }
#include "saves_ui.inc"   // [UIT 0475] the Saves tab
#include "extra_ui.inc"   // [UIT 0587] the Extra tab
#include "installer.inc"   // [UIT 0433] the first-time installer
};

static mini::vector<mini::string> split(const mini::string &s, char sep) {
    mini::vector<mini::string> out;
    mini::string cur;
    for (char c : s) {
        if (c == sep) { if (!cur.empty()) out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

static void save_shot(SDL_Renderer *ren, const mini::string &path) {
    SDL_Surface *s = SDL_RenderReadPixels(ren, nullptr);
    if (!s) { SDL_Log("screenshot failed: %s", SDL_GetError()); return; }
#if SDL_VERSION_ATLEAST(3, 4, 0)
    bool ok = SDL_SavePNG(s, path.c_str());
#else
    bool ok = SDL_SaveBMP(s, path.c_str());
#endif
    if (!ok) SDL_Log("screenshot %s: %s", path.c_str(), SDL_GetError());
    SDL_DestroySurface(s);
}

static int app_main(int argc, char **argv) {
    for (int k = 1; k < argc; k++)          // --crash-test: check that launcher-crash.txt is written
        if (!strcmp(argv[k], "--crash-test")) { volatile int *volatile p = nullptr; *p = 1; }
    App app;
    mini::string script;
    int want_w = 0, want_h = 0;
    bool relaunch = false, play_now = false;
    bool prepare = false, get_dlss = false, accept_dlss = false;   // [UIT 0540] RecompLauncher's setup step
    mini::string p_game, p_update, p_keys;
    for (int k = 1; k < argc; k++) {
        mini::string a = argv[k];
        if (a == "--prepare") prepare = true;
        else if (a.substr(0, 7) == "--game=") p_game = a.substr(7);
        else if (a.substr(0, 9) == "--update=") p_update = a.substr(9);
        else if (a.substr(0, 12) == "--prod-keys=") p_keys = a.substr(12);
        else if (a == "--get-dlss") get_dlss = true;
        else if (a == "--accept-nvidia-license") accept_dlss = true;
        if (a == "--dir" && k + 1 < argc) app.dir = argv[++k];
        else if (a == "--size" && k + 1 < argc) sscanf(argv[++k], "%dx%d", &want_w, &want_h);
        else if (a == "--script" && k + 1 < argc) script = argv[++k];
        else if (a == "--relaunch") relaunch = true;   // [UIT 0272] About > Install update > Restart launcher
        else if (a == "--play") play_now = true;       // [UIT 0378] About > Install update > Play
    }
    app.relaunched = relaunch;   // [UIT 0320] just updated: no start-up check
    if (prepare) {   // [UIT 0540] no window, no single-instance claim, no settings: the output is RecompLauncher's protocol
        if (app.dir.empty()) { const char *base = SDL_GetBasePath(); app.dir = base ? base : "."; }
        while (app.dir.size() > 1 && (app.dir.back() == '/' || app.dir.back() == '\\')) app.dir.pop_back();
        return app.prepare_run(p_game, p_update, p_keys, get_dlss, accept_dlss, !script.empty());
    }
    bool setup = app.inst_detect(argc, argv);   // [UIT 0433] UltraInstinctTears-Setup.exe (or --install): the installer
    if (app.dir.empty()) {
        const char *base = SDL_GetBasePath();
        app.dir = base ? base : ".";
    }
    while (app.dir.size() > 1 && (app.dir.back() == '/' || app.dir.back() == '\\')) app.dir.pop_back();
    // [UIT 0272] one launcher per folder (single_instance.h): a second copy brings the first forward and exits.
    // Scripts (the tests) run alongside one that is open.
    if (script.empty() && !setup && si_claim(app.dir, relaunch, 10000) == SI_HANDED_OVER) {
        SDL_Log("launcher: already open for %s: brought that one forward", app.dir.c_str());
        return 0;
    }
    app.exe = join(app.dir, "UltraInstinctTears.exe");
    app.exe_found = file_exists(app.exe);
    // DLSS goes through NVIDIA Streamline: setup.py copies these next to the exe from deps\streamline
    app.dll = file_exists(join(app.dir, "nvngx_dlss.dll")) && file_exists(join(app.dir, "sl.interposer.dll"));
    // [UIT 0070] the settings for game code the scan did not find are greyed out with its reason
    if (!setup) app.load_built();   // [UIT 0389] what the game was built with (the rebuild notice)
    if (!setup) app.lift = parse_lift_features(read_shared(join(join(app.dir, "data"), "generated/lift-features.ini")));

    mini::string err;
    app.S = parse_schema(mini::string((const char *)kSettingsIni, kSettingsIniSize), &err);
    if (!err.empty() || app.S.empty()) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ultra Instinct Tears Launcher", ("The built-in settings list is broken: " + err).c_str(), nullptr);
        return 1;
    }
    for (int i = 0; i < (int)app.S.size(); i++) app.by_key[app.S[i].key] = i;
    if (setup) app.inst_settings();   // [UIT 0433] the two typed paths
    {   // the settings file before the rename: copied to the new name once, the old file stays as a backup
        mini::string cfg = join(app.dir, "ultrainstincttears.cfg"), old = join(app.dir, "ultratears.cfg");
        if (!file_exists(cfg) && file_exists(old)) {
            if (SDL_CopyFile(old.c_str(), cfg.c_str())) {
                app.start_toast = "Settings moved to ultrainstincttears.cfg (ultratears.cfg kept as a backup)";
                SDL_Log("settings: copied %s to %s (the old file is kept as a backup)", old.c_str(), cfg.c_str());
            } else {
                SDL_Log("settings: could not copy %s to %s: %s (reading the old file)", old.c_str(), cfg.c_str(), SDL_GetError());
                cfg = old;
            }
        }
        if (!setup) app.cfg.load(cfg);
    }
    {
        SDL_PathInfo info;
        if (SDL_GetPathInfo(app.cfg.path.c_str(), &info)) app.cfg_mtime = info.modify_time;
    }
    app.gpu = detect_gpu();

    // SDL3 is per-monitor DPI aware on Windows by itself; the window asks for high pixel density below
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ultra Instinct Tears Launcher", SDL_GetError(), nullptr);
        return 1;
    }
    int w = want_w, h = want_h;
    if (w <= 0 || h <= 0) {
        SDL_Rect r{0, 0, 1600, 1000};
        SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &r);
        h = (int)(r.h * 0.74f);
        w = (int)(h * 1.6f);
        if (w > r.w * 0.92f) w = (int)(r.w * 0.92f), h = (int)(w / 1.6f);
        w = mini::max(w, 960), h = mini::max(h, 600);
    }
    app.win = SDL_CreateWindow(setup ? "Ultra Instinct Tears Setup" : "Ultra Instinct Tears Launcher", w, h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
    if (!app.win) { SDL_Log("window: %s", SDL_GetError()); return 1; }
    SDL_SetWindowMinimumSize(app.win, 960, 600);
    app.ren = SDL_CreateRenderer(app.win, nullptr);
    if (!app.ren) { SDL_Log("renderer: %s", SDL_GetError()); return 1; }
    if (SDL_Surface *icon = SDL_LoadPNG_IO(SDL_IOFromConstMem(kUitIconPng, kUitIconPngSize), true)) {
        SDL_SetWindowIcon(app.win, icon);   // also when the exe has no icon resource
        app.logo = SDL_CreateTextureFromSurface(app.ren, icon);
        SDL_DestroySurface(icon);
    }
    app.load_look(setup);   // [UIT 0597]
    SDL_SetRenderVSync(app.ren, 1);
    SDL_SetWindowPosition(app.win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    app.d.reg = io.Fonts->AddFontFromMemoryTTF((void *)kInterRegular, (int)kInterRegularSize, 18.0f, &fc);
    app.d.semi = io.Fonts->AddFontFromMemoryTTF((void *)kInterSemiBold, (int)kInterSemiBoldSize, 18.0f, &fc);
    ImGui_ImplSDL3_InitForSDLRenderer(app.win, app.ren);
    ImGui_ImplSDLRenderer3_Init(app.ren);

    app.cmds = split(script, ';');
    app.snap = !app.cmds.empty();
    if (!setup) app.mods_reload();
    if (!app.inbox.empty() && app.start_toast.empty())
        app.start_toast = app.plural((long long)app.inbox.size(), "mod is", "mods are") + " waiting in mods-inbox: Mods tab, Install from mods-inbox";
    app.build_items();
    app.clamp_focus();
    if (app.cmds.empty() && !setup && app.confirm_unasked()) app.setup_after_confirm = true, app.ask_confirm_layout();   // [UIT 0270] scripts: the firstrun command
    SDL_ShowWindow(app.win);
    app.now = SDL_GetTicksNS() / 1e9;
    if (app.cmds.empty() && !setup) app.startup_check(App::kUcheckDelay);   // [UIT 0320] scripts: the startupcheck command
    if (play_now && !setup && app.cmds.empty() && app.exe_found && app.modal.kind == Modal::None) app.play(false);   // [UIT 0378]

    mini::vector<SDL_Gamepad *> pads;
    Uint64 last = SDL_GetTicksNS();
    while (!app.quit) {
        SDL_Event e;
        bool minimized = SDL_GetWindowFlags(app.win) & SDL_WINDOW_MINIMIZED;
        if (si_raise_requested()) {   // [UIT 0272] a second copy was started: this one comes forward (also while the game runs)
            SDL_ShowWindow(app.win);
            if (minimized) SDL_RestoreWindow(app.win);
            SDL_RaiseWindow(app.win);
            minimized = false;
            SDL_Log("launcher: started again: window brought forward");
        }
        // [UIT 0304] while the game runs the launcher works only when it is the front window (settings can be changed;
        // they take effect at the next start), at no more than ~30 frames a second; otherwise it only waits for the game
        bool front = !minimized && (!app.cmds.empty() || (SDL_GetWindowFlags(app.win) & SDL_WINDOW_INPUT_FOCUS));
        if ((app.running && !front) || (minimized && app.cmds.empty())) SDL_WaitEventTimeout(nullptr, 250);
        else if (app.running && app.cmds.empty()) SDL_WaitEventTimeout(nullptr, 30);
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_QUIT: app.request_quit(); break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                app.reload_if_changed();   // also while the game runs: its overlay may have saved a setting
                if (!app.running) app.mods_check = 0;   // a mod copied in by hand shows at once
                front = !minimized;
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:   // [UIT 0304] saved before the game (its overlay) can write the file again
                if (app.save_at >= 0) { app.save_at = 0; app.save_now(); }
                if (app.cmds.empty()) front = false;
                break;
            case SDL_EVENT_DROP_BEGIN: app.drop_open = true; break;
            case SDL_EVENT_DROP_FILE:
                if (e.drop.data) app.dropped.push_back(e.drop.data);
                break;
            case SDL_EVENT_DROP_COMPLETE: app.drop_open = false; break;
            case SDL_EVENT_GAMEPAD_ADDED:
                if (SDL_Gamepad *p = SDL_OpenGamepad(e.gdevice.which)) pads.push_back(p);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                for (size_t k = 0; k < pads.size(); k++)
                    if (SDL_GetGamepadID(pads[k]) == e.gdevice.which) { SDL_CloseGamepad(pads[k]); pads.erase(pads.begin() + k); break; }
                break;
            default: break;
            }
            if (app.running && !front) continue;      // the game has the controller and keyboard now
            switch (e.type) {
            case SDL_EVENT_KEY_DOWN: app.key_down(e.key); break;
            case SDL_EVENT_TEXT_INPUT:
                app.text_input(e.text.text);
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN: app.pad_button(e.gbutton.button, true); break;
            case SDL_EVENT_GAMEPAD_BUTTON_UP: app.pad_button(e.gbutton.button, false); break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION: app.pad_axis(e.gaxis.axis, e.gaxis.value / 32767.0f); break;
            case SDL_EVENT_MOUSE_MOTION:
                if (mini::fabs(e.motion.xrel) + mini::fabs(e.motion.yrel) > 1.5f || app.dev == Device::Keyboard) {
                    app.mx = e.motion.x, app.my = e.motion.y;
                    app.mouse_moved = true;
                    app.dev = Device::Keyboard;
                    if (app.drag >= 0) app.slider_set(app.drag_hit, app.mx);
                }
                if (app.svturn) app.sv_turn(e.motion.xrel, e.motion.yrel);   // [UIT 0582]
                if (app.svlift) app.sv_lift(e.motion.yrel * 0.006f / app.d.s / SDL_sqrtf(app.sv.view.zoom));
                if (app.xp.drag) app.x_map_move(e.motion.xrel, e.motion.yrel);   // [UIT 0587]
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                app.dev = Device::Keyboard;
                // [UIT 0454] the keyboard dialog: a mouse button binds, except a left click on the dialog's buttons
                if (app.modal.kind == Modal::Bind && !app.modal.bind_pad &&
                    (e.button.button != SDL_BUTTON_LEFT || !app.on_modal_button(e.button.x, e.button.y))) {
                    app.bind_mouse(e.button.button);
                    break;
                }
                if (e.button.button == SDL_BUTTON_LEFT) app.click(e.button.x, e.button.y);
                else if (e.button.button == SDL_BUTTON_X1) app.push(A_Back);
                else if (e.button.button == SDL_BUTTON_RIGHT) app.sv_right_drag(true);   // [UIT 0588]
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_RIGHT) app.svlift = false;
                if (e.button.button == SDL_BUTTON_LEFT) app.drag = -1, app.svturn = false, app.xp.drag = false;
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                if (app.sv_wheel(e.wheel.y)) break;   // [UIT 0582]
                if (app.modal.kind == Modal::None && app.tab != TAB_PLAY && app.tab != TAB_ABOUT) {
                    app.scroll_to[app.tab] -= e.wheel.y * app.d.px(90);
                    app.follow = false;
                    app.mouse_moved = true;
                }
                break;
            default: break;
            }
        }
        if (app.eat_slash) app.eat_slash--;
        Uint64 t = SDL_GetTicksNS();
        app.dt = mini::min(0.1, (t - last) / 1e9);
        last = t;
        app.now = t / 1e9;
        if (!app.start_toast.empty()) app.flash(app.start_toast), app.start_toast.clear();
        if (app.running) app.poll_game();
        app.ucheck_poll();   // [UIT 0320] also in the background: stops the check if the game is running
        if (app.running && !front) continue;
        app.poll_task();
        if (setup) app.inst_poll();   // [UIT 0433]
        if (!app.dropped.empty() && !app.drop_open) app.drop_done();
        if (!setup) app.mods_poll();
        if (!app.cmds.empty()) app.script_step();
        app.pad_seen(pads);
        if (app.modal.kind == Modal::Bind && !app.snap && app.now >= app.modal.bind_until) app.bind_cancel("No press in time");
        app.pad_repeat(pads);
        app.run_actions();
        if (app.save_at >= 0 && app.now >= app.save_at) app.save_now();
        if (SDL_GetWindowFlags(app.win) & SDL_WINDOW_MINIMIZED) continue;

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        app.frame();
        ImGui::Render();
        SDL_SetRenderDrawColor(app.ren, 6, 20, 27, 255);
        SDL_RenderClear(app.ren);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), app.ren);
        if (!app.shot_path.empty()) { save_shot(app.ren, app.shot_path); app.shot_path.clear(); }
        SDL_RenderPresent(app.ren);
        if (!app.cmds.empty() && app.cmd_i >= app.cmds.size() && app.cmd_wait == 0) app.quit = true;
    }
    if (app.save_at >= 0) { app.save_at = 0; app.save_now(); }
    app.ucheck_stop("the launcher closed");   // [UIT 0320]

    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    app.pics.stop(), app.armor.stop(), app.texts.stop();   // [UIT 0581]
    if (app.logo) SDL_DestroyTexture(app.logo);
    app.drop_look();
    ImGui::DestroyContext();
    for (auto *p : pads) SDL_CloseGamepad(p);
    SDL_DestroyRenderer(app.ren);
    SDL_DestroyWindow(app.win);
    SDL_Quit();
    return 0;
}

// What SDL_main_impl.h would add: SDL_RunApp gives app_main UTF-8 arguments on Windows (from the wide command line)
// and marks SDL's main as ready. The GUI subsystem (WinMainCRTStartup in crt2.o) still starts at main().
int main(int argc, char **argv) {
    install_crash_handler();
#ifdef _WIN32
    (void)argc, (void)argv;
    return SDL_RunApp(0, nullptr, app_main, nullptr);     // NULL: SDL reads the wide command line
#else
    return SDL_RunApp(argc, argv, app_main, nullptr);
#endif
}
