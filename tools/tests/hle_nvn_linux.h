/* [UIT 0461] Builds src/gfx/nvn/hle_nvn.c (written for Windows with the Darwin shims of src/gfx/compat) on Linux for box
 * tests that include it: a few names the shims and glibc both define. Used with -include. */
#define _GNU_SOURCE 1
#include <malloc.h>
#include <pthread.h>
#include <unistd.h>
#define getpagesize uit_test_getpagesize   /* gfx_compat.h has its own */
#define _msize malloc_usable_size
#define __stdcall
