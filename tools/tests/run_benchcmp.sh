#!/bin/sh
# [UIT 0572] Builds and runs test_benchcmp.cpp: the report writer (uit_bench.c) is C, the comparison C++.
set -e
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
${UIT_CC:-clang} -c -O2 -Isrc/host src/host/uit_bench.c -o "$d/bench.o"
${UIT_CXX:-clang++} -O2 -Wall -Ilauncher -Isrc/host tools/tests/test_benchcmp.cpp "$d/bench.o" -lm -o "$d/t"
"$d/t"
