#!/bin/sh
# [UIT 0574] builds and runs test_framegen.cpp: UIT's Vulkan device, frame generation and AMD's SDK parts, no game
set -e
cd "$(dirname "$0")/../.."
F=third_party/FidelityFX; O=$(mktemp -d); trap 'rm -rf "$O"' EXIT
SDL=${UIT_SDL3:-/usr}; VKH=${UIT_VULKAN_HEADERS:-/usr/include}
I="-Isrc/vk -Isrc/gfx -Isrc -Isrc/runtime -Isrc/host -I$VKH -I$SDL/include"
S="$F/sdk/src"
for f in src/vk/vk_fg.cpp src/vk/vk_fsr3.cpp $S/backends/vk/ffx_vk.cpp $S/components/fsr3upscaler/ffx_fsr3upscaler.cpp \
         $S/components/frameinterpolation/ffx_frameinterpolation.cpp $S/components/opticalflow/ffx_opticalflow.cpp $S/shared/*.cpp; do
    clang++ -std=c++17 -O1 -g -w $SAN $I -include $F/ffx_compat.h -I$F/sdk/include -I$S/shared -I$S/backends/shared -I$F/spirv -I$F -c "$f" -o "$O/$(basename "$f").o" &
done; wait
for f in src/vk/vk.c src/vk/latency.c src/vk/dlss.c src/vk/dlss_sl.c src/host/uit_display.c; do clang -std=gnu11 -DTOTK_NO_DLSS -O1 -g -w $SAN $I -Isrc/runtime/platform/posix -c $f -o "$O/$(basename $f).o"; done
clang++ -std=c++17 -O1 -g -w $SAN $I tools/tests/test_framegen.cpp "$O"/*.o -L$SDL/lib -lSDL3 -Wl,-rpath,$SDL/lib -lpthread -lm -o "$O/t"
"$O/t" "$@"
