/* [UIT 0482] Field of view (src/host/uit_fov.c) */
#ifndef UIT_FOV_H
#define UIT_FOV_H
#ifdef __cplusplus
extern "C" {
#endif
#define UIT_FOV_MIN 70
#define UIT_FOV_MAX 140
int uit_fov_parse(const char *e);   /* TOTK_FOV text -> percent (100: the game's own, also for anything else) */
int uit_fov_get(void);              /* the percent in use (TOTK_FOV at the first call) */
void uit_fov_set(int pct);          /* live (the overlay) */
int uit_fov_available(void);        /* the lift has the patch */
void uit_fov_photo(float zoom);     /* [UIT 0585] photo mode: on top of it (1: nothing) */
int totk_fov_on(void);              /* the lift's switch */
#ifdef __cplusplus
}
#endif
#endif
