// [UIT 0494] TOTK_FOG_PROBE=1 (launcher: Advanced > Developer tools > Capture > Log fog passes (test)): a log, nothing else.
// The picture is not changed: draws are only read. Blended draws into a float colour target (the game's lit scene; fog
// layers, clouds, particles and light volumes are blended into it) are grouped per frame by their shaders, targets and
// blend state, and one frame every TOTK_FOG_PROBE_EVERY seconds (default 2) is written to diag/fog-probe-<date>-<time>.txt:
//   F <frame> <local time> passes <groups> draws <draws>
//   P <fs key> <vs key> n=<draws> rt=<serial>:<VkFormat>:<w>x<h> d=<serial>:<VkFormat>|- z=<test><write><func>
//     b=<src>/<dst>/<op>,<src a>/<dst a>/<op a> cb=c<slot>:<bytes>#<hash>,...
//   V <fs key> c<slot>#<hash> <the first TOTK_FOG_PROBE_VEC4 vec4 (default 8, at most 64) as floats>
// A V line is written only when that shader's buffer differs from the last one written for it, so a region change
// shows as new V lines and a still scene as P lines only. Blend factors and ops are NVN's numbers, as the draw trace's.
#pragma once
#include <stdint.h>
#include <stdio.h>

enum { VKB_FOG_CB = 8 };
typedef struct {
    const char *fs_key, *vs_key;                       // the translations' keys (NULL: none)
    uint64_t rt_serial; uint32_t rt_fmt, w, h;         // colour target 0
    uint64_t d_serial; uint32_t d_fmt;                 // depth target (d_serial 0: none)
    uint8_t dt, dw, df;                                // depth test, write, function
    uint8_t src_rgb, dst_rgb, eq_rgb, src_a, dst_a, eq_a;
    int ncb;
    struct { uint8_t slot; uint32_t size; const void *p; } cb[VKB_FOG_CB];   // the fragment shader's uniform buffers
} vkb_fog_draw;

int vkb_fog_probe_on(void);
// one blended draw into the scene colour; frame: presents so far; wall: seconds since 1970 (local time in the log)
void vkb_fog_note(const vkb_fog_draw *d, uint64_t frame, double wall);
void vkb_fog_flush(void);                              // the frame collected so far (also at exit)
// tests: write to f instead of the diag file, sample every `every` seconds, `vec4` per V line
void vkb_fog_test_setup(FILE *f, double every, int vec4);
