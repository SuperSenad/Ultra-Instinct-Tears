#!/bin/sh
# [UIT 0581] Builds and runs test_gamepics.cpp: the ASTC decoder is C, the rest C++, so it takes two compilers' worth of a line.
# UIT_SDL3=<prefix>: an SDL3 install (else pkg-config's).
set -e
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
inc=${UIT_SDL3:+-I$UIT_SDL3/include}
lib=${UIT_SDL3:+-L$UIT_SDL3/lib -Wl,-rpath,$UIT_SDL3/lib}
${UIT_CC:-clang} -O2 -c src/gfx/tex/astc.c -o "$d/astc.o"
${UIT_CXX:-clang++} -std=c++17 -O1 -fno-exceptions -fno-rtti -Wall $UIT_SAN -Ilauncher ${inc:-$(pkg-config --cflags sdl3)} tools/tests/test_gamepics.cpp \
    launcher/gamepics.cpp launcher/gametext.cpp "$d/astc.o" ${lib:-$(pkg-config --libs-only-L sdl3)} -lSDL3 -lzstd -lm -ldl -lpthread -o "$d/t"
TMPDIR="$d" SDL_VIDEO_DRIVER=offscreen "$d/t" "$@"
