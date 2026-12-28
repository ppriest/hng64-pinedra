#!/bin/sh
# The PC programs, with clang on Windows: sh bench/build.sh [name ...] -> build/<name>.exe
cd "$(dirname "$0")/.." && mkdir -p build
F="-O2 -g -Wall -Wextra -ffp-contract=off -frounding-math -D_CRT_SECURE_NO_WARNINGS"
for t in ${*:-check_interp}; do clang $F -o build/$t.exe bench/$t.c bench/replay.c bench/replay_io.c src/machine/machine.c src/mips/interp.c src/mips/access.c || exit 1; done
