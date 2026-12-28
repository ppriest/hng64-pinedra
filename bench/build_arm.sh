#!/bin/sh
# In WSL: sh bench/build_arm.sh [name ...] -> build/arm/<name>, static, for the board and for qemu-arm
cd "$(dirname "$0")/.." && mkdir -p build/arm/o
F="-O3 -g -marm -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -Wall -Wextra -Wno-misleading-indentation -ffp-contract=off -frounding-math"
for f in src/mips/access src/machine/machine bench/replay_io bench/stub_io; do arm-linux-gnueabihf-gcc $F -mgeneral-regs-only -c -o build/arm/o/$(basename $f).o $f.c || exit 1; done     # see access.c
for f in src/mips/interp src/mips/dynarec bench/replay; do arm-linux-gnueabihf-gcc $F -c -o build/arm/o/$(basename $f).o $f.c || exit 1; done
for t in ${*:-check_dyn time_dyn}; do arm-linux-gnueabihf-gcc $F -static -o build/arm/$t bench/$t.c build/arm/o/*.o -lm || exit 1; done
