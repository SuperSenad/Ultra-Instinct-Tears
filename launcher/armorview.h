// [UIT 0582] The model viewer of the save editor: loads and draws (armor3d.h) on a thread of its own, so the page never waits.
#pragma once
#include "armorgpu.h"

namespace ut {

struct Wear3 { mini::string id; int dye = 0; bool operator==(const Wear3 &o) const { return id == o.id && dye == o.dye; } };

struct ArmorView {
    enum State { Off, Loading, Ready, Missing };      // Off: no game files or no unpacker
    void start(const mini::string &romfs, const mini::string &unpacker);   // the first call only
    // What to show; asked every frame, drawn again only when something is different. w, h: the size on the screen in pixels.
    void want(const mini::vector<Wear3> &pieces, const View3 &v, int w, int h, double now, double clock);   // clock: seconds into his animation; standing still: always the same
    State state();                                    // of what was asked for last
    SDL_Texture *frame(SDL_Renderer *ren);            // the newest picture of it (its size: tw, th)
    int tw = 0, th = 0;
    mini::string log;                                 // a file for one line at the end: what drew it and how fast
    bool on_card();
    bool settled();                                   // the picture is of what was asked for, at its best (scripts)
    void stop();
private:
    struct Want { mini::vector<Wear3> p; View3 v; int w = 0, h = 0; double clock = 0; bool fine = false; unsigned serial = 0; };
    mini::string root, tool;
    SDL_Mutex *mu = nullptr;
    SDL_Condition *cv = nullptr;
    SDL_Thread *th_ = nullptr;
    bool started = false, quit = false;
    Want req;                                         // mu
    unsigned done = 0;                                // mu: the last one drawn
    State st = Off;                                   // mu
    unsigned char *px = nullptr;                      // mu: a finished picture not yet a texture
    int pw = 0, ph = 0;
    SDL_Texture *tex = nullptr;
    double changed = 0;
    bool card = false;                                // mu: drawn by the graphics card, always at its best
    void work();
    static int SDLCALL worker(void *self);
};

}  // namespace ut
