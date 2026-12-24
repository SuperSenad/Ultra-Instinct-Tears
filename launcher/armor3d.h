// [UIT 0582] The armor of the save editor as a model that can be turned: read from the player's installed game files, like the
// pictures (gamepics.h), and drawn here on the processor into a plain picture, so it works on every PC and in the tests.
#pragma once
#include "gamepics.h"

namespace ut {

struct Tex3 {                      // RGBA8 with smaller copies
    int w = 0, h = 0, levels = 0;
    size_t off[14] = {};
    unsigned char *px = nullptr;
    bool cutout = false;           // its alpha says where there is nothing
    void free() { SDL_free(px); px = nullptr; w = h = levels = 0; cutout = false; }
};
struct Mat3 { mini::string name, albedo, normal, spec, ao; int ta = -1, tn = -1, ts = -1, to = -1; unsigned char wrap[2] = {}; bool skin = false, hidden = false; float tint = 1;
              mini::vector<mini::string> dyes;       // its color texture by dye, where the game's table names one (0: as it comes)
              mini::vector<mini::string> groups; };   // the names it goes by when another piece covers it
struct Vert3 { float p[3], n[3], t[4], u[2]; };
struct Mesh3 { mini::string name; int mat = 0; mini::vector<Vert3> v; mini::vector<uint32_t> i; };

// unpacks a MeshCodec file (third_party/meshcodec, a program of its own)
typedef mini::function<bool(const Bytes &mc, Bytes *bfres)> Unpack3;

struct Model3 {
    mini::string actor;            // the armor's id: Armor_001_Head
    int dye = -1;
    mini::vector<Mesh3> mesh;
    mini::vector<Mat3> mat;
    mini::vector<Tex3> tex;
    mini::vector<mini::string> texname;
    mini::vector<mini::string> covers;   // the groups this piece hides on Link and on the other pieces
    float lo[3] = {}, hi[3] = {};

    bool load(GameFiles &g, const mini::string &id, int dye_index, const Unpack3 &unpack, mini::string *why);
    void set_dye(GameFiles &g, int dye_index);   // 0: as it comes, 1 .. 15: the game's dyes (saveedit's list has the same order)
    void free();
    ~Model3() { free(); }
    Model3() {}
    Model3(const Model3 &) = delete;
    Model3 &operator=(const Model3 &) = delete;
private:
    int texture(GameFiles &g, const mini::string &name);
};
// the model file of an armor piece ("Armor_001.Armor_001_Head_A"), from its actor pack
bool armor_model(GameFiles &g, const mini::string &id, mini::string *model);
// Several pieces worn together: what one covers is hidden on the others (one piece alone: everything shows).
void wear3(Model3 *const *m, int n);
// Link himself (his face and skin), and his hair for when he wears nothing on his head: ids for Model3::load
// (kHand3: his right hand, which is Rauru's and a model by itself)
extern const char *const kLink3, *const kHair3, *const kHand3;
// the parts, also for the tests
bool bfres_read(const Bytes &b, Model3 *m, mini::string *why);
bool dyes_read(const Bytes &anim, const char *table, Model3 *m);   // the "Head_ftp" of an .anim.bfres: fills Mat3::dyes
bool txtg_read(const Bytes &b, Tex3 *t);

struct View3 { float yaw = 0.5f, pitch = 0.1f, zoom = 1; int threads = 4; };
// where it is seen from: turn (rows), the middle, the size, the distance, pixels at distance 1. False: nothing to see.
struct Cam3 { float R[9], mid[3], rad, dist, fit; };
bool camera3(const Model3 *const *m, int n, const View3 &v, int w, int h, Cam3 *c);
// The models together in one picture: w x h RGBA8, see-through where there is nothing. fine: four samples a pixel.
void render3(const Model3 *const *m, int n, const View3 &v, int w, int h, bool fine, unsigned char *rgba);

}  // namespace ut
