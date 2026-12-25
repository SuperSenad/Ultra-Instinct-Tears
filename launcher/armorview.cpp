// [UIT 0582] see armorview.h
#include "armorview.h"
#include <string.h>

namespace ut {

// uit-meshcodec (third_party/meshcodec): the packed file in, the model out. It says it worked with 0 and the size its header promises.
static bool run_unpacker(const mini::string &tool, const Bytes &mc, Bytes *out) {
    if (mc.n < 12) return false;
    uint32_t f = mc.p[8] | mc.p[9] << 8 | mc.p[10] << 16 | (uint32_t)mc.p[11] << 24;
    size_t size = (size_t)(f >> 5) << (f & 15), n = 0;
    const char *args[] = {tool.c_str(), nullptr};
    SDL_PropertiesID pr = SDL_CreateProperties();
    SDL_SetPointerProperty(pr, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(pr, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_Process *p = SDL_CreateProcessWithProperties(pr);
    SDL_DestroyProperties(pr);
    if (!p) return false;
    SDL_IOStream *in = SDL_GetProcessInput(p);
    size_t at = 0;
    while (in && at < mc.n) {   // (the pipe does not wait: a full one is tried again)
        size_t k = SDL_WriteIO(in, mc.p + at, mc.n - at);
        at += k;
        if (!k) { if (SDL_GetIOStatus(in) != SDL_IO_STATUS_NOT_READY) break; SDL_Delay(1); }
    }
    if (in) SDL_CloseIO(in);
    int code = -1;
    out->p = (unsigned char *)SDL_ReadProcess(p, &n, &code);
    out->n = n;
    SDL_DestroyProcess(p);
    if (code || n != size) { out->free(); return false; }
    return true;
}

// (The names are the game's. Those that need a thing in his hands look odd without it and are not here.)
const LinkAnim kLinkAnims[] = {
    {"Nml_Lookaround", "Look around", 192, false},
    {"Random_Nml_Wait_RelaxUpper", "Stretch", 222, false},
    {"Random_Nml_Wait_WonderHand", "Look at hand", 293, false},
    {"Random_Nml_Wait_ShakeHand", "Shake hand", 210, false},
    {"Random_Nml_Wait_Nemui", "Sleepy", 453, false},
    {"Nml_Talk_Hello", "Wave", 40, false},
    {"Nml_Talk_Yes", "Nod", 22, false},
    {"Nml_Talk_Surprise", "Surprised", 80, false},
    {"Nml_Talk_Embarrass", "Embarrassed", 96, false},
    {"Nml_Get", "Found something", 34, false},
    {"SelfCameraPose_OnthehipHandR", "Selfie: hand on hip", 48, true},
    {"SelfCameraPose_RaiseHandL", "Selfie: hand up", 48, true},
    {"Nml_Move_Walk", "Walk", 24, true},
    {"Nml_Move_Run", "Run", 24, true},
    {"Nml_Move_Dash", "Sprint", 24, true},
    {"Nml_Wait_JumpHigh", "High jump", 85, false},
    {"Sword_Attack_S1", "Attack", 21, false},
    {"Sword_Attack_Ninja", "Sneakstrike", 60, false},
    {"BareHands_Throw_Throw", "Throw", 29, false},
    {"Climb_Wall_Move_U", "Climb", 24, true},
    {"Swim_Move_Fast_F", "Swim", 40, true},
    {"Float_Glide_N", "Paraglide", 216, false},
    {"Eat_Normal", "Eat", 110, false},
    {"Nml_Cold_Wait", "Cold", 70, true},
    {"Nml_Hot_Wait", "Hot", 120, true},
    {"Nml_Tired_Wait", "Out of breath", 44, true},
    {"ShakeOffWater", "Shake off water", 36, false},
    {"Nml_Wait_Enemy_Bokoblin", "Act like a Bokoblin", 40, true},
    {"Nml_Wait_Enemy_Moriblin", "Act like a Moblin", 45, true},
    {"Nml_Wait_Enemy_Lizalfos", "Act like a Lizalfos", 60, true},
    {"Nml_Wait_Enemy_Lynel", "Act like a Lynel", 48, true},
};
const int kLinkAnimCount = (int)(sizeof kLinkAnims / sizeof *kLinkAnims);
double play_length(int frames, bool loop) {
    double t = mini::max(frames, 1) / 30.0;
    return loop ? t * mini::max(1.0, SDL_ceil(3.0 / t)) : t;
}

// [UIT 0588] The animations the models on the screen can have: Link's, or those of the creature shown.
struct AnimSet {
    mini::vector<mini::string> from;                  // the files, the best first
    mini::vector<AnimName3> names;
    Anim3 idle, play;
    mini::string tried;                               // the last one asked for, there or not
    mini::vector<Bytes> file;                         // kept once something was played
    void drop() { for (Bytes &b : file) b.free(); file.clear(); }
    void open(GameFiles &g) { if (file.empty()) for (const mini::string &f : from) { Bytes b; g.read_zs(("Model/" + f + ".anim.bfres.zs").c_str(), &b); file.push_back(b); } }
    bool read(const char *name, Anim3 *a) { for (Bytes &b : file) if (b.p && anim_read(b, name, a)) return true; return false; }
    void start(GameFiles &g, const mini::vector<mini::string> &f, bool link) {
        drop();
        from = f, names.clear(), idle = Anim3(), play = Anim3(), tried.clear();
        if (from.empty()) return;
        open(g);
        if (!link) for (Bytes &b : file) if (b.p) anim_names(b, &names);
        // how he stands: the game's own loop. (Link's little gestures between, Random_Nml_Wait_*, all cross his chest, lift a hand to
        // his face or drop his head, so the armor could not be seen.)
        static const char *const first[] = {"Nml_Wait", "Wait", "Wait_A", "Wait_Loop", "Wait_Default", "Body_Wait", "Wait_Sword", "Idle", "Idling", "Stay_Loop", "Wait_Battle", "Swim_Wait", "Move_Swim", "Swim", "Swim_Slow", "Fly", "Fly_Loop", "Float", "Move_Walk", "Walk", "Move"};
        for (const char *n : first) if (idle.frames <= 0) read(n, &idle);
        for (const char *part : {"Wait", "Swim", "Fly", "Move", ""}) for (size_t i = 0; i < names.size() && idle.frames <= 0; i++) if (names[i].frames > 10 && strstr(names[i].name.c_str(), part) && !strstr(names[i].name.c_str(), "Dead") && !strstr(names[i].name.c_str(), "Damage")) read(names[i].name.c_str(), &idle);
        drop();
    }
    void want(GameFiles &g, const mini::string &name) {
        if (name == tried) return;
        tried = name, play = Anim3();
        if (name.empty()) return;
        open(g);
        read(name.c_str(), &play);
    }
};

int SDLCALL ArmorView::worker(void *self) { ((ArmorView *)self)->work(); return 0; }

void ArmorView::work() {
    GameFiles g;
    bool have = g.open(root);
    Unpack3 unpack = [this](const Bytes &mc, Bytes *o) { return run_unpacker(tool, mc, o); };
    struct Kept { Model3 m; mini::string id; bool ok = false; unsigned used = 0; bool fresh = false; mini::vector<mini::string> built; };
    static constexpr int kKeep = 14;                  // the models last shown (about 10 MB each)
    mini::vector<Kept *> kept;
    unsigned drawn = 0;
    ArmorGpu gpu;
    AnimSet anim;
    auto stand = [&](Model3 &m, const Want *w) {
        Pose3 p;
        double clock = w ? w->clock : 0;
        if (anim.idle.frames > 0) p.a = &anim.idle, p.ta = (float)SDL_fmod(clock * 30, anim.idle.frames);
        if (w && !w->play.empty() && anim.play.frames > 0 && p.a) {   // [UIT 0588] into it and back out of it in a fifth of a second
            p.b = &anim.play, p.tb = (float)SDL_fmod(w->played * 30, anim.play.frames + 0.01);
            p.mix = (float)mini::clamp(mini::min(w->played, w->length - w->played) / 0.2, 0.0, 1.0);
        }
        m.pose(p);
    };
    int count = 0, size[2] = {};
    float sum = 0, worst = 0;                         // how long a picture takes: said once at the end
    int tried = SDL_GetHintBoolean("UIT_ARMOR_CPU", false) ? 1 : 0;   // the card is asked for once, after the first picture is there
    SDL_LockMutex(mu);
    if (!have) st = Off;
    while (!quit) {
        if (!have || req.serial == drawn || req.p.empty()) {
            if (drawn && !tried) {
                tried = 1;
                SDL_UnlockMutex(mu);
                bool ok = gpu.open();
                SDL_LockMutex(mu);
                card = ok;
                if (ok) drawn = 0;                    // the same picture again, now from the card
                continue;
            }
            SDL_WaitCondition(cv, mu);
            continue;
        }
        Want w = req;
        SDL_UnlockMutex(mu);
        Model3 *set[8];
        int n = 0;
        bool main_ok = false;
        for (size_t i = 0; i < w.p.size() && n < 8; i++) {
            Kept *k = nullptr;
            for (Kept *q : kept) if (q->id == w.p[i].id) k = q;
            if (!k) {
                if (kept.size() >= kKeep) {
                    size_t old = 0;
                    for (size_t q = 1; q < kept.size(); q++) if (kept[q]->used < kept[old]->used) old = q;
                    k = kept[old], gpu.forget(&k->m), k->m.free(), k->ok = false;
                } else {
                    void *mem = SDL_malloc(sizeof(Kept));
                    if (!mem) break;
                    k = new (mini_place{}, mem) Kept, kept.push_back(k);
                }
                k->id = w.p[i].id;
                mini::string why;
                Uint64 t0 = SDL_GetTicksNS();
                const mini::string &data = w.p[i].data;
                k->built.clear();
                if (data.empty()) {
                    k->ok = k->m.load(g, k->id, w.p[i].dye, unpack, &why);
                    if (k->ok && k->id.rfind("Weapon_", 0) == 0) k->m.stand_up(k->id.rfind("Weapon_Bow_", 0) == 0);
                }
                else {
                    Bytes f;
                    const unsigned char *b = (const unsigned char *)data.c_str();
                    size_t bn = data.size();
                    if (data.rfind("file:", 0) == 0) g.read(data.c_str() + 5, &f), b = f.p, bn = f.n;
                    mini::vector<Part3> ps;
                    k->ok = b && cai_parts(b, bn, &ps) && k->m.load_build(g, b, bn, unpack, &why);
                    for (const Part3 &q : ps) k->built.push_back(q.actor);
                    f.free();
                }
                k->fresh = k->ok;
                if (!k->ok) SDL_Log("save editor: no model for %s: %s", k->id.c_str(), why.c_str());
                else if (SDL_GetTicksNS() - t0 > 250000000ull) SDL_Log("save editor: the model of %s took %d ms", k->id.c_str(), (int)((SDL_GetTicksNS() - t0) / 1000000));
            }
            k->used = w.serial + 1;
            if (!k->ok) continue;
            if (k->m.dye != w.p[i].dye) k->m.set_dye(g, w.p[i].dye);
            if (!i) main_ok = true;
            set[n++] = &k->m;
        }
        if (main_ok) {   // [UIT 0588] whose animations: Link's for what he wears, else the creature's own
            bool link = false;
            mini::vector<mini::string> from;
            for (int i = 0; i < n; i++) link |= set[i]->actor == kLink3 || set[i]->actor.rfind("Armor_", 0) == 0;
            if (link) from.push_back("Player_Animation"); else from = set[0]->anim_from;
            bool same = from.size() == anim.from.size();
            for (size_t i = 0; i < from.size() && same; i++) same = from[i] == anim.from[i];
            if (!same) {
                anim.start(g, from, link);
                for (Kept *q : kept) q->fresh |= q->ok && q->m.actor == set[0]->actor;
            }
            anim.want(g, w.play);
            for (Kept *q : kept) for (int i = 0; i < n; i++) if (&q->m == set[i] && q->fresh) stand(q->m, nullptr), q->m.bounds(), q->fresh = false;
            SDL_LockMutex(mu);
            stands = anim.idle.frames > 0, shown = w.p[0].id;
            for (Kept *q : kept) if (&q->m == set[0]) built = q->built;
            if (!same) names = anim.names;
            SDL_UnlockMutex(mu);
        }
        unsigned char *out = main_ok ? (unsigned char *)SDL_malloc((size_t)w.w * w.h * 4) : nullptr;
        if (out) {
            wear3(set, n);
            Uint64 t0 = SDL_GetTicksNS();
            if (anim.idle.frames > 0) for (int i = 0; i < n; i++) stand(*set[i], &w);
            w.v.threads = mini::clamp(SDL_GetNumLogicalCPUCores() / 2, 1, 8);
            if (!gpu.ok() || !gpu.render(set, n, w.v, w.w, w.h, out)) render3(set, n, w.v, w.w, w.h, w.fine, out);
            if (gpu.ok()) { float ms = (SDL_GetTicksNS() - t0) / 1e6f; count++, sum += ms, worst = mini::max(worst, ms), size[0] = w.w, size[1] = w.h; }
        }
        float circ[2][RING][2];
        bool fl = out && floor3(set, n, w.v, w.w, w.h, RING, &circ[0][0][0]);   // [UIT 0598]
        drawn = w.serial;
        SDL_LockMutex(mu);
        SDL_free(px);
        pfloor = fl;
        if (fl) memcpy(pring, circ, sizeof pring);
        px = out, pw = w.w, ph = w.h, done = w.serial;
        st = out ? Ready : Missing, card = gpu.ok();
    }
    SDL_UnlockMutex(mu);
    if (drawn && !log.empty()) {
        char t[256];
        if (count) SDL_snprintf(t, sizeof t, "The armor viewer drew %d pictures on the graphics card, %.1f ms each, the slowest %.1f ms (last %d x %d).\n", count, sum / count, worst, size[0], size[1]);
        else SDL_snprintf(t, sizeof t, "The armor viewer drew on the processor%s%s.\n", tried ? ": " : "", tried ? gpu.why : "");
        SDL_SaveFile(log.c_str(), t, strlen(t));
    }
    anim.drop();
    gpu.close();
    for (Kept *k : kept) { k->~Kept(); SDL_free(k); }
}

void ArmorView::start(const mini::string &romfs, const mini::string &unpacker) {
    if (started) return;
    started = true;
    root = romfs, tool = unpacker;
    if (root.empty() || tool.empty()) return;
    mu = SDL_CreateMutex(), cv = SDL_CreateCondition();
    st = Loading;
    th_ = SDL_CreateThread(worker, "armor viewer", this);
}

void ArmorView::want(const mini::vector<Wear3> &p, const View3 &v, int w, int h, double now, double clock, const mini::string &play, double played, double length) {
    if (!th_ || w < 8 || h < 8) return;
    SDL_LockMutex(mu);
    bool other = !(req.p.size() == p.size());
    for (size_t i = 0; i < p.size() && !other; i++) other = !(req.p[i] == p[i]);
    if (!card) clock = SDL_floor(clock * 30) / 30, played = SDL_floor(played * 30) / 30;      // on the processor: as many pictures as the animation has
    bool turn = req.clock != clock || req.v.yaw != v.yaw || req.v.pitch != v.pitch || req.v.zoom != v.zoom || req.v.height != v.height || !(req.play == play) || req.w != w || req.h != h;
    bool first = other && (req.p.empty() || p.empty() || !(req.p[0].id == p[0].id));
    if (other || turn) {
        req.p = p, req.v = v, req.w = w, req.h = h, req.clock = clock, req.play = play, req.played = played, req.length = length, req.serial++;
        req.fine = !turn || card;               // while it turns: one sample a pixel, the smooth picture when it stops
        changed = now;
        if (first && st != Off) st = Loading;
        SDL_SignalCondition(cv);
    } else if (!req.fine && now - changed > 0.12) {
        req.fine = true, req.serial++;
        SDL_SignalCondition(cv);
    }
    SDL_UnlockMutex(mu);
}

bool ArmorView::moves() {
    if (!th_) return false;
    SDL_LockMutex(mu);
    bool s = stands;
    SDL_UnlockMutex(mu);
    return s;
}
bool ArmorView::parts(const mini::string &id, mini::vector<mini::string> *out) {
    if (!th_) return false;
    SDL_LockMutex(mu);
    bool s = st == Ready && shown == id;
    if (s) *out = built;
    SDL_UnlockMutex(mu);
    return s;
}
bool ArmorView::anims(const mini::string &id, mini::vector<AnimName3> *out) {
    if (!th_) return false;
    SDL_LockMutex(mu);
    bool s = st == Ready && shown == id;
    if (s) *out = names;
    SDL_UnlockMutex(mu);
    return s;
}

ArmorView::State ArmorView::state() {
    if (!th_) return Off;
    SDL_LockMutex(mu);
    State s = st;
    SDL_UnlockMutex(mu);
    return s;
}

SDL_Texture *ArmorView::frame(SDL_Renderer *ren) {
    if (!th_) return nullptr;
    SDL_LockMutex(mu);
    unsigned char *p = px;
    int w = pw, h = ph;
    px = nullptr;
    if (p) { floor = pfloor; memcpy(ring, pring, sizeof ring); }
    SDL_UnlockMutex(mu);
    if (p) {
        if (!tex || tw != w || th != h) {
            if (tex) SDL_DestroyTexture(tex);
            tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
            tw = w, th = h;
            if (tex) SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        }
        if (tex) SDL_UpdateTexture(tex, nullptr, p, w * 4);
        SDL_free(p);
    }
    return tex;
}

bool ArmorView::on_card() {
    if (!th_) return false;
    SDL_LockMutex(mu);
    bool c = card;
    SDL_UnlockMutex(mu);
    return c;
}

bool ArmorView::settled() {
    if (!th_) return true;
    SDL_LockMutex(mu);
    bool s = st == Off || req.p.empty() || (done == req.serial && (req.fine || st == Missing) && !px);
    SDL_UnlockMutex(mu);
    return s;
}

void ArmorView::stop() {
    if (th_) {
        SDL_LockMutex(mu);
        quit = true;
        SDL_SignalCondition(cv);
        SDL_UnlockMutex(mu);
        SDL_WaitThread(th_, nullptr);
        th_ = nullptr;
    }
    if (tex) SDL_DestroyTexture(tex);
    SDL_free(px);
    tex = nullptr, px = nullptr;
    if (cv) SDL_DestroyCondition(cv);
    if (mu) SDL_DestroyMutex(mu);
    cv = nullptr, mu = nullptr;
}

}  // namespace ut
