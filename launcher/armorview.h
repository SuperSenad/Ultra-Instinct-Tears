// [UIT 0582] The model viewer of the save editor: loads and draws (armor3d.h) on a thread of its own, so the page never waits.
#pragma once
#include "armorgpu.h"

namespace ut {

// data: a build of Autobuild to show instead of an actor (id: any name of its own): its bytes, or "file:" and a path in the game files
struct Wear3 { mini::string id; int dye = 0; mini::string data; bool operator==(const Wear3 &o) const { return id == o.id && dye == o.dye; } };
// [UIT 0588] What can be played on Link, under the names the buttons show. frames: its length; loop: it goes round.
struct LinkAnim { const char *name, *label; int frames; bool loop; };
extern const LinkAnim kLinkAnims[];
extern const int kLinkAnimCount;
// how far an animation played once is (seconds): it goes round for about three seconds if it loops, then back to standing
double play_length(int frames, bool loop);

struct ArmorView {
    enum State { Off, Loading, Ready, Missing };      // Off: no game files or no unpacker
    void start(const mini::string &romfs, const mini::string &unpacker);   // the first call only
    // What to show; asked every frame, drawn again only when something is different. w, h: the size on the screen in pixels.
    void want(const mini::vector<Wear3> &pieces, const View3 &v, int w, int h, double now, double clock, const mini::string &play = "", double played = 0, double length = 0);   // play: an animation, played: how long ago it was started. clock: seconds into his animation; standing still: always the same
    bool moves();                                     // [UIT 0588] it has an animation of its own to stand in
    bool anims(const mini::string &id, mini::vector<AnimName3> *out);   // the animations of this creature (false: it is not on the screen yet)
    bool parts(const mini::string &id, mini::vector<mini::string> *out);   // [UIT 0589] the actors this build is made of
    State state();                                    // of what was asked for last
    SDL_Texture *frame(SDL_Renderer *ren);            // the newest picture of it (its size: tw, th)
    int tw = 0, th = 0;
    enum { RING = 40 };
    float ring[2][RING][2] = {};                      // [UIT 0598] two circles on the floor around it, in pixels of the picture
    bool floor = false;                               // they are known
    mini::string log;                                 // a file for one line at the end: what drew it and how fast
    bool on_card();
    bool settled();                                   // the picture is of what was asked for, at its best (scripts)
    void stop();
private:
    struct Want { mini::vector<Wear3> p; View3 v; int w = 0, h = 0; double clock = 0; mini::string play; double played = 0, length = 0; bool fine = false; unsigned serial = 0; };
    mini::string root, tool;
    SDL_Mutex *mu = nullptr;
    SDL_Condition *cv = nullptr;
    SDL_Thread *th_ = nullptr;
    bool started = false, quit = false;
    Want req;                                         // mu
    unsigned done = 0;                                // mu: the last one drawn
    State st = Off;                                   // mu
    bool stands = false;                              // mu
    mini::string shown;                               // mu: whose the next two are
    mini::vector<AnimName3> names;                    // mu
    mini::vector<mini::string> built;                 // mu
    unsigned char *px = nullptr;                      // mu: a finished picture not yet a texture
    int pw = 0, ph = 0;
    float pring[2][RING][2] = {};                     // mu: the circles of px
    bool pfloor = false;                              // mu
    SDL_Texture *tex = nullptr;
    double changed = 0;
    bool card = false;                                // mu: drawn by the graphics card, always at its best
    void work();
    static int SDLCALL worker(void *self);
};

}  // namespace ut
