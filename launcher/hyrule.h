// [UIT 0587] What the Extra tab reads from a save, without any drawing: the path Link walked (footprint.sav), what was found on the
// map (progress.sav, with the tables of Marc Robledo's savegame editor in map_tables.inc), and the builds of Autobuild.
#pragma once
#include "saveedit.h"

namespace ut {

enum Layer3 { L_Sky, L_Surface, L_Depths };
struct Step3 { short x, z; unsigned char layer; bool jump; };     // metres, north is -z; jump: he did not walk here from the last one
struct Path3 { mini::vector<Step3> step; float x = 0, y = 0, z = 0; Layer3 layer = L_Surface; };   // and where he is now
bool path_read(const mini::string &footprint, Path3 *p);

struct MapSpot { short x, z, y; unsigned long long id; };          // y as the save counts it: 105 more than the game shows
struct MapKind { const char *name; const MapSpot *spot; int n; int how; unsigned value; };
const MapKind *map_kinds(int *n);
// what a schema stone (or a Yiga schematic) builds: "Fanplane"
const char *schema_name(bool yiga, int i);
Layer3 spot_layer(const MapSpot &s);
// which places of a kind were found, in the order of its table
void map_found(const save::Save &s, const MapKind &k, mini::vector<bool> *found);

struct Build3 { int at = 0, number = 0; mini::string cai; };      // at: its place in the save's list; number: as Autobuild orders them
void builds_read(const save::Save &s, mini::vector<Build3> *b);
// a .cai file as other editors write it: the build, then where the camera was
mini::string build_file(const save::Save &s, const Build3 &b);
bool build_valid(const mini::string &file);
// puts a .cai file in the place of a build the save has. False: it does not fit there, nothing is changed.
bool build_replace(save::Save *s, int at, const mini::string &file);

}  // namespace ut
