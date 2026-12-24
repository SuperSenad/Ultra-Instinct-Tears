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

int SDLCALL ArmorView::worker(void *self) { ((ArmorView *)self)->work(); return 0; }

void ArmorView::work() {
    GameFiles g;
    bool have = g.open(root);
    Unpack3 unpack = [this](const Bytes &mc, Bytes *o) { return run_unpacker(tool, mc, o); };
    struct Kept { Model3 m; mini::string id; bool ok = false; unsigned used = 0; };
    static constexpr int kKeep = 14;                  // the models last shown (about 10 MB each)
    mini::vector<Kept *> kept;
    unsigned drawn = 0;
    ArmorGpu gpu;
    // [UIT 0584] how he stands: the game's own loop. (Its little gestures between, Random_Nml_Wait_*, all cross his chest, lift a hand
    // to his face or drop his head, so the armor could not be seen.)
    Anim3 idle;
    if (have) {
        Bytes b;
        if (g.read_zs("Model/Player_Animation.anim.bfres.zs", &b)) anim_read(b, "Nml_Wait", &idle);
        b.free();
    }
    auto stand = [&](Model3 &m, double clock) {
        Pose3 p;
        if (idle.frames > 0) p.a = &idle, p.ta = (float)SDL_fmod(clock * 30, idle.frames);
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
                k->ok = k->m.load(g, k->id, w.p[i].dye, unpack, &why);
                if (k->ok) stand(k->m, 0), k->m.bounds();
                if (!k->ok) SDL_Log("save editor: no model for %s: %s", k->id.c_str(), why.c_str());
                else if (SDL_GetTicksNS() - t0 > 250000000ull) SDL_Log("save editor: the model of %s took %d ms", k->id.c_str(), (int)((SDL_GetTicksNS() - t0) / 1000000));
            }
            k->used = w.serial + 1;
            if (!k->ok) continue;
            if (k->m.dye != w.p[i].dye) k->m.set_dye(g, w.p[i].dye);
            if (!i) main_ok = true;
            set[n++] = &k->m;
        }
        unsigned char *out = main_ok ? (unsigned char *)SDL_malloc((size_t)w.w * w.h * 4) : nullptr;
        if (out) {
            wear3(set, n);
            Uint64 t0 = SDL_GetTicksNS();
            if (idle.frames > 0) for (int i = 0; i < n; i++) stand(*set[i], w.clock);
            w.v.threads = mini::clamp(SDL_GetNumLogicalCPUCores() / 2, 1, 8);
            if (!gpu.ok() || !gpu.render(set, n, w.v, w.w, w.h, out)) render3(set, n, w.v, w.w, w.h, w.fine, out);
            if (gpu.ok()) { float ms = (SDL_GetTicksNS() - t0) / 1e6f; count++, sum += ms, worst = mini::max(worst, ms), size[0] = w.w, size[1] = w.h; }
        }
        drawn = w.serial;
        SDL_LockMutex(mu);
        SDL_free(px);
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

void ArmorView::want(const mini::vector<Wear3> &p, const View3 &v, int w, int h, double now, double clock) {
    if (!th_ || w < 8 || h < 8) return;
    SDL_LockMutex(mu);
    bool other = !(req.p.size() == p.size());
    for (size_t i = 0; i < p.size() && !other; i++) other = !(req.p[i] == p[i]);
    if (!card) clock = SDL_floor(clock * 30) / 30;      // on the processor: as many pictures as the animation has
    bool turn = req.clock != clock || req.v.yaw != v.yaw || req.v.pitch != v.pitch || req.v.zoom != v.zoom || req.w != w || req.h != h;
    bool first = other && (req.p.empty() || p.empty() || !(req.p[0].id == p[0].id));
    if (other || turn) {
        req.p = p, req.v = v, req.w = w, req.h = h, req.clock = clock, req.serial++;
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
