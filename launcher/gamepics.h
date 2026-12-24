// [UIT 0581] The game's own item pictures, read from the player's installed game files (data/romfs). Nothing of them comes with
// UIT and nothing is written: a picture is read, unpacked and kept in memory while the save editor shows it.
#pragma once
#include <SDL3/SDL.h>
#include <stdint.h>
#include "mini.h"

namespace ut {

// ---- the file formats, without threads or windows (tools/tests/test_gamepics.cpp)
struct Bytes { unsigned char *p = nullptr; size_t n = 0; void free() { SDL_free(p); p = nullptr; n = 0; } };
struct GameFiles {
    // root: a folder with romfs.bin + runtime-index.bin (tools/pack_romfs.py), or one of plain files. False: neither.
    bool open(const mini::string &root);
    void close();
    bool find(const char *path, uint64_t *off, uint64_t *size) const;   // the packed form only
    bool read(const char *path, Bytes *out);
    bool has(const char *path) const;
    // a .zs file unpacked, with the dictionary its frame names (Pack/ZsDic.pack.zs)
    bool read_zs(const char *path, Bytes *out);
    ~GameFiles() { close(); }
private:
    mini::string root;
    SDL_IOStream *bin = nullptr;
    Bytes idx, dic;             // the index; the unpacked ZsDic archive
    uint64_t count = 0, strs = 0;
    bool packed = false, dic_tried = false;
    bool unzs(const Bytes &in, Bytes *out);
};
// A .bntx with one 2D ASTC picture (the item pictures are all ASTC 4x4 sRGB, the map 12x12): RGBA8 rows, SDL_malloc'ed. False: another kind of file.
bool bntx_rgba(const unsigned char *b, size_t n, int *w, int *h, unsigned char **rgba);

// Block-linear (the console's order) to rows: bx x by blocks of bpb (8 / 16) bytes, 1 << layout GOBs a block (made lower for small
// pictures, as the console does). Reads only inside n: false when a block is not there.
bool deblock(const unsigned char *src, size_t n, unsigned bx, unsigned by, unsigned bpb, unsigned layout, unsigned char *out);

// ---- pictures by name ("Armor_001_Head", "Armor_001_Head_Blue"), decoded on a thread of their own
// [UIT 0586] "photo:<anything>|<caption.sav>": the photo of a save. [UIT 0587] "map:G_05-04_02": a tile of the map (an h after it: at half its size).
// [UIT 0588] "book:Enemy_Bokoblin_Junior": from the Hyrule Compendium
struct GamePics {
    enum State { Off, Loading, Ready, Missing };       // Off: there are no game files to read
    void start(const mini::string &romfs);              // the first call only; "" or a folder without the game: Off
    // The picture, or null with *st saying why. A name asked for is loaded; the newest wishes go first.
    SDL_Texture *get(SDL_Renderer *ren, const mini::string &name, State *st = nullptr, double now = 0, double *since = nullptr);
    void frame(SDL_Renderer *ren, double now);          // once a frame: finished pictures become textures, old ones go
    void stop();                                        // before the renderer goes
    bool settled();                                     // nothing is being loaded (scripted screenshots)
private:
    struct Pic { mini::string name; State st = Loading; SDL_Texture *tex = nullptr; double used = 0, since = 0; unsigned char *px = nullptr; int w = 0, h = 0; bool asked = false; };
    mini::vector<Pic *> pics;
    mini::string root;
    SDL_Mutex *mu = nullptr;
    SDL_Condition *cv = nullptr;
    SDL_Thread *th = nullptr;
    bool started = false, quit = false, off = false;
    mini::vector<Pic *> todo;                           // mu
    int busy = 0;                                       // mu
    Pic *find(const mini::string &name);
    static int SDLCALL worker(void *self);
};

}  // namespace ut
