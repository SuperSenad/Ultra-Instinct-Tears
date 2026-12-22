// [UIT 0567] src/host/nv_profile.h against a model of the driver's settings database.
//   cc -O2 -Wall -Werror -Isrc/host tools/tests/test_nv_profile.c -o /tmp/nvp && /tmp/nvp
// (The structures were compared with NVIDIA nvapi.h, release 590, by static_assert on size, version and offsets.)
#include <stdio.h>
#include "nv_profile.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d %s\n", __LINE__, #c); fails++; } } while (0)
typedef struct { int profile, app, set, other; uint32_t val; int predefined; } db;   // profile: 0 none, 1 there
static db disk, mem; static int saves, sessions, fail_at, glob, no_driver;
static int eq(const uint16_t *a, const uint16_t *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static const uint16_t EXE[] = u"E:\\Games\\UltraInstinctTears.exe", TITLE[] = u"Ultra Instinct Tears";
static int f_init(void) { return no_driver ? -6 : 0; }
static int f_create(void **s) { *s = &mem; sessions++; return 0; }
static int f_destroy(void *s) { (void)s; sessions--; return 0; }
static int f_load(void *s) { (void)s; mem = disk; return 0; }
static int f_save(void *s) { (void)s; if (fail_at == 1) return -137; disk = mem; saves++; return 0; }
static int f_find_app(void *s, const uint16_t *n, void **p, nvp_app *a) { (void)s; CHECK(a->version == (20492u | 4u << 16)); if (!mem.app || !eq(n, EXE)) return NVP_NO_APP; *p = &mem.profile; return 0; }
static int f_find_prof(void *s, const uint16_t *n, void **p) { (void)s; if (!mem.profile || !eq(n, TITLE)) return NVP_NO_PROFILE; *p = &mem.profile; return 0; }
static int f_new_prof(void *s, nvp_profile *np, void **p) { (void)s; CHECK(np->version == (4116u | 1u << 16) && eq(np->name, TITLE) && !mem.profile); mem.profile = 1; *p = &mem.profile; return 0; }
static int f_new_app(void *s, void *p, nvp_app *a) { (void)s; CHECK(p == &mem.profile && eq(a->app, EXE) && !mem.app); mem.app = 1; return 0; }
static int f_get(void *s, void *p, uint32_t id, nvp_setting *v) {
    (void)s; CHECK(p == &mem.profile && id == NVP_PRESENT_ID && v->version == (12320u | 1u << 16));
    if (mem.set) { v->current.u32 = mem.val; v->location = 0; v->is_predefined = (uint32_t)mem.predefined; return 0; }
    if (glob >= 0) { v->current.u32 = (uint32_t)glob; v->location = 1; return 0; }
    return NVP_NO_SETTING;
}
static int f_set(void *s, void *p, nvp_setting *v) { (void)s; CHECK(p == &mem.profile && v->id == NVP_PRESENT_ID && v->type == 0); mem.set = 1; mem.val = v->current.u32; mem.predefined = 0; return 0; }
static int f_del(void *s, void *p, uint32_t id) { (void)s; CHECK(p == &mem.profile && id == NVP_PRESENT_ID && mem.set); mem.set = 0; return 0; }
static void *query(uint32_t id) {
    switch (id) {
    case 0x0150e828: return (void *)f_init; case 0x0694d52e: return (void *)f_create; case 0xdad9cff8: return (void *)f_destroy; case 0x375dbd6b: return (void *)f_load;
    case 0xfcbc7e14: return (void *)f_save; case 0xeee566b2: return (void *)f_find_app; case 0x7e4a9a0b: return (void *)f_find_prof; case 0xcc176068: return (void *)f_new_prof;
    case 0x4347a9de: return (void *)f_new_app; case 0x73bf8338: return (void *)f_get; case 0x577dd202: return (void *)f_set; case 0xe4a26362: return (void *)f_del;
    }
    return NULL;
}
static void *nothing(uint32_t id) { (void)id; return NULL; }
static int go(int mode, int *v) { const char *st; int e; int r = nvp_present(query, EXE, TITLE, mode, v, &st, &e); CHECK(!sessions); return r; }
int main(void) {
    int v; const char *st; int e;
    glob = -1;
    CHECK(nvp_present(nothing, EXE, TITLE, 1, &v, &st, &e) == NVPR_NONE);
    no_driver = 1; CHECK(go(1, &v) == NVPR_NONE && !saves); no_driver = 0;
    CHECK(go(-1, &v) == NVPR_SAME && v == -1 && !saves && !disk.profile);              // reading makes nothing
    CHECK(go(0, &v) == NVPR_SAME && !saves && !disk.profile);                           // nothing to undo
    CHECK(go(1, &v) == NVPR_SET && v == 1 && saves == 1 && disk.profile && disk.app && disk.set && disk.val == 1);
    CHECK(go(1, &v) == NVPR_SAME && saves == 1);                                        // written once
    CHECK(go(-1, &v) == NVPR_SAME && v == 1);
    CHECK(go(0, &v) == NVPR_CLEARED && !disk.set && disk.profile && disk.app && saves == 2);
    CHECK(go(0, &v) == NVPR_SAME && saves == 2);
    glob = NVP_LAYERED; CHECK(go(1, &v) == NVPR_SAME && saves == 2);                    // the global choice does it already
    CHECK(go(0, &v) == NVPR_SAME && saves == 2); glob = -1;                             // and is not ours to remove
    disk = (db){1, 1, 1, 7, NVP_NATIVE, 0}; CHECK(go(1, &v) == NVPR_SET && disk.val == 1 && disk.other == 7);   // the player's profile: only this value
    disk = (db){1, 0, 0, 7, 0, 0}; CHECK(go(1, &v) == NVPR_SET && disk.app && disk.other == 7);   // the .exe moved: its profile is used again
    disk = (db){0}; fail_at = 1;
    CHECK(nvp_present(query, EXE, TITLE, 1, &v, &st, &e) == NVPR_FAILED && e == -137 && !strcmp(st, "SaveSettings") && !disk.profile && !sessions);
    printf(fails ? "%d FAILED\n" : "ok\n", fails);
    return fails != 0;
}
