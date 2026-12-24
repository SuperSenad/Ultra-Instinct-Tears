// [UIT 0587] see hyrule.h
#include "hyrule.h"
#include <string.h>

namespace ut {

static uint32_t rd32(const mini::string &s, size_t o) {
    const unsigned char *p = (const unsigned char *)s.c_str() + o;
    return o + 4 <= s.size() ? p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24 : 0;
}
static float rdf(const mini::string &s, size_t o) { uint32_t v = rd32(s, o); float f; memcpy(&f, &v, 4); return f; }

// footprint.sav: his place at 0x158, then how many points there is room for, then the points in the order he made them. A point:
// z in bits 20 .. 31 (bit 19: negative), x in bits 6 .. 18 (bit 5: negative), bit 4: the Depths, bit 3: the surface.
bool path_read(const mini::string &f, Path3 *p) {
    p->step.clear();
    if (f.size() < 0x168 || rd32(f, 0) != 0x01020304u) return false;
    uint32_t n = rd32(f, 0x164);
    if (n > (f.size() - 0x168) / 4) return false;
    p->x = rdf(f, 0x158), p->y = rdf(f, 0x15c), p->z = rdf(f, 0x160);
    if (!(p->x > -20000 && p->x < 20000 && p->z > -20000 && p->z < 20000)) p->x = p->z = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = rd32(f, 0x168 + (size_t)i * 4);
        if (!v) continue;
        Step3 s;
        s.x = (short)(v >> 6 & 0x1fff), s.z = (short)(v >> 20);
        if (v & 0x20) s.x = (short)-s.x;
        if (v & 0x80000) s.z = (short)-s.z;
        s.layer = v & 0x10 ? L_Depths : v & 8 ? L_Surface : L_Sky;
        const Step3 *l = p->step.empty() ? nullptr : &p->step.back();
        s.jump = !l || (l->x - s.x) * (l->x - s.x) + (l->z - s.z) * (l->z - s.z) > 150 * 150;
        p->step.push_back(s);
    }
    float h = p->y - 105;
    p->layer = h < -300 ? L_Depths : h > 750 ? L_Sky : L_Surface;
    return true;
}

#include "map_tables.inc"

const MapKind *map_kinds(int *n) { *n = (int)(sizeof kMapKinds / sizeof *kMapKinds); return kMapKinds; }
const char *schema_name(bool yiga, int i) {
    int n = yiga ? (int)(sizeof kYigaNames / sizeof *kYigaNames) : (int)(sizeof kStoneNames / sizeof *kStoneNames);
    return i < 0 || i >= n ? "" : (yiga ? kYigaNames : kStoneNames)[i];
}
Layer3 spot_layer(const MapSpot &s) { int h = s.y - 105; return h < -300 ? L_Depths : h > 750 ? L_Sky : L_Surface; }

void map_found(const save::Save &s, const MapKind &k, mini::vector<bool> *found) {
    found->clear();
    mini::vector<unsigned long long> ids;
    if (k.how == 3 && s.table_end)     // the numbers of everything done that has no variable of its own, at the end of the save
        for (size_t o = s.u32((int)s.table_end); o >= 0x28 && o + 8 <= s.data.size(); o += 8) {
            unsigned long long v = s.u32((int)o) | (unsigned long long)s.u32((int)o + 4) << 32;
            if (!v) break;
            ids.push_back(v);
        }
    for (int i = 0; i < k.n; i++) {
        bool f = false;
        if (k.how == 3) { for (unsigned long long v : ids) if (v == k.spot[i].id) { f = true; break; } }
        else {
            int o = s.slot((uint32_t)k.spot[i].id);
            uint32_t v = o < 0 ? 0 : s.u32(o);
            f = k.how == 2 ? v == k.value : v != 0;
        }
        found->push_back(f);
    }
}

// ---- Autobuild
enum { kBuild = 6688 };
static int build_at(const save::Save &s, int at) {     // the offset of a build's bytes; -1: there is none
    int o = s.array("AutoBuilder.Draft.Content.CombinedActorInfo");
    if (o < 0 || at < 0 || at >= s.array_len(o)) return -1;
    size_t p = (size_t)o + 4;
    for (int i = 0;; i++) {
        if (p + 4 > s.data.size()) return -1;
        size_t n = s.u32((int)p);
        if (n > s.data.size() - p - 4) return -1;
        if (i == at) return n == kBuild ? (int)p + 4 : -1;
        p += 4 + n;
    }
}
bool build_valid(const mini::string &f) { return (f.size() == kBuild || f.size() == kBuild + 24 || f.size() == kBuild + 1152) && !memcmp(f.c_str(), "CmbAct", 6); }
void builds_read(const save::Save &s, mini::vector<Build3> *b) {
    b->clear();
    int ix = s.array("AutoBuilder.Draft.Content.Index");
    for (int i = 0; ix >= 0 && i < s.array_len(ix) && i < 64; i++) {
        int32_t v = (int32_t)s.u32(ix + 4 + i * 4);
        int o = v < 0 ? -1 : build_at(s, i);
        if (o < 0) continue;
        Build3 q;
        q.at = i, q.number = v, q.cai = s.data.substr((size_t)o, kBuild);
        if (!build_valid(q.cai)) continue;
        b->push_back(q);
        for (size_t k = b->size() - 1; k > 0 && (*b)[k - 1].number > (*b)[k].number; k--) { Build3 t = (*b)[k]; (*b)[k] = (*b)[k - 1]; (*b)[k - 1] = t; }
    }
}
static int cam_at(const save::Save &s, const char *name, int at) {
    int o = s.array(name);
    return o >= 0 && at < s.array_len(o) && (size_t)o + 4 + at * 12 + 12 <= s.data.size() ? o + 4 + at * 12 : -1;
}
mini::string build_file(const save::Save &s, const Build3 &b) {
    mini::string f = b.cai;
    for (const char *n : {"AutoBuilder.Draft.Content.CameraPos", "AutoBuilder.Draft.Content.CameraAt"}) {
        int o = cam_at(s, n, b.at);
        if (o < 0) f.append(mini::string(12, '\0')); else f.append(s.data.substr((size_t)o, 12));
    }
    return f;
}
bool build_replace(save::Save *s, int at, const mini::string &file) {
    int o = build_at(*s, at);
    if (o < 0 || !build_valid(file)) return false;
    memcpy(&s->data[(size_t)o], file.c_str(), kBuild);
    if (file.size() == kBuild + 24) {
        int p = cam_at(*s, "AutoBuilder.Draft.Content.CameraPos", at), a = cam_at(*s, "AutoBuilder.Draft.Content.CameraAt", at);
        if (p >= 0 && a >= 0) memcpy(&s->data[(size_t)p], file.c_str() + kBuild, 12), memcpy(&s->data[(size_t)a], file.c_str() + kBuild + 12, 12);
    }
    return true;
}

}  // namespace ut
