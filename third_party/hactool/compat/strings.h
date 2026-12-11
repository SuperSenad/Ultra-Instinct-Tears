/* [UIT 0531] Ultra Instinct Tears: the builder's trimmed MSYS2 CLANG64 sysroot has no strings.h (the UCRT has the
   functions under their Microsoft names). Only main.c includes it, for strcasecmp. Not part of upstream hactool. */
#ifndef UIT_COMPAT_STRINGS_H
#define UIT_COMPAT_STRINGS_H
#include <string.h>
#ifndef strcasecmp
#define strcasecmp _stricmp
#endif
#ifndef strncasecmp
#define strncasecmp _strnicmp
#endif
#endif
