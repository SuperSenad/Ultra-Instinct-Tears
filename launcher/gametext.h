// [UIT 0586] Texts of the player's installed game (Mals/USen.Product.*.sarc.zs, English like the launcher): the names of places, and
// [UIT 0588] the Hyrule Compendium. Read once on a thread of its own; nothing of them comes with UIT and nothing is written.
#pragma once
#include "gamepics.h"

namespace ut {

struct GameText {
    struct Line { mini::string id, text; };
    struct Book { mini::string id, name, text; };         // the Compendium: "Enemy_Bokoblin_Junior", "Bokoblin", what it says
    void start(const mini::string &romfs);                // the first call only
    bool ready();                                         // it is read (also when there was nothing to read)
    const char *place(const char *id);                    // "TowerR01": "Lookout Landing Skyview Tower"; "" unknown or not yet
    const mini::vector<Book> &book() { return books; }    // once ready
    void stop();
private:
    mini::string root;
    SDL_Thread *th = nullptr;
    SDL_AtomicInt done = {};
    bool started = false;
    mini::vector<Line> places;                            // sorted by id
    mini::vector<Book> books;
    static int SDLCALL worker(void *self);
};
// the texts of one .msbt: fn(label, text as UTF-8, a line break as a space). False: damaged.
bool msbt_read(const unsigned char *b, size_t n, const mini::function<void(const mini::string &, const mini::string &)> &fn);

}  // namespace ut
