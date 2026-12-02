// [UIT 0492] HDR10 on the replayer's side (vkb_hdr.c; see src/vk/present_hdr.h): the game's float frame for the
// present, the tonemap swap at shader load, the tonemap's constants in the support buffer.
#pragma once
#include "vkb.h"

int vkb_hdr_on(void);   // uit_hdr_on, cached
// a draw into dst; src: the one same-size float texture it copies from full screen (else NULL). The last such copy
// into the presented texture, with no draw into it after, is its float frame.
void vkb_hdr_drawn(vkb_image *dst, vkb_image *src);
vkb_image *vkb_hdr_source(const vkb_image *win);   // the presented texture's float frame, or NULL (SDR this frame)
void vkb_hdr_image_gone(const vkb_image *im);       // vkb_tex.c: the image is destroyed
// vkb_shader.c load: a fragment shader's SPIR-V (malloc'd, before its bindings are remapped) rewritten when HDR10 is on
void vkb_hdr_shader(uint32_t **spv, size_t *nbytes, const char *key);
void vkb_hdr_frame(void);
void vkb_support_write(uint32_t off, const void *p, size_t n);   // vkb_draw.c: bytes of the support buffer (host-visible)   // each frame: the tonemap's constants (the overlay's changes) into the support buffer
