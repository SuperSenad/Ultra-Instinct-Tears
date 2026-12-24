/* [UIT 0482] Field of view (TOTK_FOV: percent of the game's own vertical view angle, 70..140; empty or 100: the
 * game's own). The lift multiplies the angle the two camera routines load by totk_fov_factor when totk_fov_on()
 * (tools/lifter/patches.py FOV). uit_fov_set changes it while the game runs (the in-game overlay). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uit_fov.h"

extern const int main_fov_patch __attribute__((weak));   /* the lift's flag (main_table.c); none: an older lift */

float totk_fov_factor = 1.0f;
static volatile int fov_pct = -1;

int uit_fov_parse(const char *e) {
    if (!e || !*e || !strcmp(e, "-")) return 100;
    char rest;
    int v;
    if (sscanf(e, "%d%c", &v, &rest) == 1 && v >= UIT_FOV_MIN && v <= UIT_FOV_MAX) return v;
    return 100;
}
static int patched(void) { return &main_fov_patch && main_fov_patch; }

static volatile float photo_zoom = 1.0f;   /* [UIT 0585] */
void uit_fov_set(int pct) {
    if (pct < UIT_FOV_MIN || pct > UIT_FOV_MAX) pct = 100;
    fov_pct = pct;
    totk_fov_factor = pct / 100.0f * photo_zoom;
}
void uit_fov_photo(float zoom) {
    int pct = uit_fov_get();
    photo_zoom = zoom > 0.05f && zoom < 4.0f ? zoom : 1.0f;
    totk_fov_factor = pct / 100.0f * photo_zoom;
}
int uit_fov_get(void) {
    if (fov_pct < 0) {
        const char *e = getenv("TOTK_FOV");
        int v = uit_fov_parse(e);
        if (e && *e && strcmp(e, "-") && v == 100 && strcmp(e, "100"))
            fprintf(stderr, "[totk] TOTK_FOV=%s is not %d..%d: the game's own field of view\n", e, UIT_FOV_MIN, UIT_FOV_MAX);
        if (v != 100) fprintf(stderr, "[totk] field of view %d%% of the game's own%s\n", v,
                              patched() ? "" : ": not in this build (lift it again: About > Rebuild the game), the game's own");
        uit_fov_set(v);
    }
    return fov_pct;
}
int uit_fov_available(void) { return patched(); }
int totk_fov_on(void) { return patched() && (uit_fov_get() != 100 || photo_zoom != 1.0f); }
