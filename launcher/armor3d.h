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
struct Hold3 { uint16_t bone[4]; float w[4]; };       // the bones a vertex hangs on (all shares 0: none)
struct Mesh3 { mini::string name; int mat = 0; mini::vector<Vert3> v; mini::vector<uint32_t> i;
               mini::vector<Vert3> rest; mini::vector<Hold3> hold; };   // as in the file, before any pose

// [UIT 0584] The game's own animations of Link (Model/Player_Animation.anim.bfres)
struct Curve3 { int at = 0; mini::vector<float> t, c; int n = 1; };        // what it moves; the times and n numbers a key: 4 cubic, 2 straight, 1 steps
struct Track3 { mini::string bone; bool has[3] = {}; float base[9] = {}; mini::vector<Curve3> curve; };   // sizes, turns (X Y Z), places
struct Anim3 { mini::string name; float frames = 0; mini::vector<Track3> track; };
bool anim_read(const Bytes &b, const char *name, Anim3 *a);
// [UIT 0588] every animation of a file, by name and length (in frames, 30 a second)
struct AnimName3 { mini::string name; int frames = 0; };
void anim_names(const Bytes &b, mini::vector<AnimName3> *out);
struct Bone3 { mini::string name; int parent = -1; float s[3], r[4], t[3]; bool euler = true; float undo[12]; };
// Every bone's place at a moment: an animation, or two while one goes over into the other (mix: the share of b)
struct Pose3 { const Anim3 *a = nullptr, *b = nullptr; float ta = 0, tb = 0, mix = 0; };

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
    mini::vector<Bone3> bone;
    mini::vector<mini::string> anim_from;   // [UIT 0588] the files its animations are in (Model/<name>.anim.bfres.zs), the best first
    unsigned moved = 0;                  // counts the poses: the card's copy is as old as its number
    float lo[3] = {}, hi[3] = {};

    bool load(GameFiles &g, const mini::string &id, int dye_index, const Unpack3 &unpack, mini::string *why);
    // [UIT 0589] a build of Autobuild: every part where it is glued, as one model
    bool load_build(GameFiles &g, const unsigned char *cai, size_t n, const Unpack3 &unpack, mini::string *why);
    void set_dye(GameFiles &g, int dye_index);   // 0: as it comes, 1 .. 15: the game's dyes (saveedit's list has the same order)
    void pose(const Pose3 &p);           // no animation: standing, arms down
    void stand_up(bool bow);             // [UIT 0588] a weapon lies along Z in its file (a bow along X): its tip up, its front to the viewer
    void bounds();                       // lo, hi: the room it takes as it stands now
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

// height: what is in the middle of the picture, from the feet (-1) to the head (1)
struct View3 { float yaw = 0.5f, pitch = 0.1f, zoom = 1; int threads = 4; float height = 0; };
// where it is seen from: turn (rows), the middle, the size, the distance, pixels at distance 1. False: nothing to see.
struct Cam3 { float R[9], mid[3], rad, dist, fit; };
bool camera3(const Model3 *const *m, int n, const View3 &v, int w, int h, Cam3 *c);
// [UIT 0598] two circles on the floor around the models, as the camera sees them: 2 x k points (x, y) in pixels
bool floor3(const Model3 *const *m, int n, const View3 &v, int w, int h, int k, float *xy);
// The models together in one picture: w x h RGBA8, see-through where there is nothing. fine: four samples a pixel.
void render3(const Model3 *const *m, int n, const View3 &v, int w, int h, bool fine, unsigned char *rgba);

// [UIT 0589] the parts of a build (.cai, or AutoBuilder.Draft.Content.CombinedActorInfo of a save)
enum { kCaiSize = 6688, kCaiParts = 21 };
struct Part3 { mini::string actor; float m[12]; };       // where it is: three rows of four
bool cai_parts(const unsigned char *b, size_t n, mini::vector<Part3> *out);

}  // namespace ut
