// [UIT 0563] exclusive fullscreen (present_excl.c); all but vkp_excl_mode on the present thread
#pragma once
#include "vk.h"
#include <SDL3/SDL.h>
int vkp_excl_mode(void);
const void *vkp_excl_next(const void *next, SDL_Window *w);
void vkp_excl_poll(VkSwapchainKHR sc, SDL_Window *w);
int vkp_excl_lost(VkResult r);
