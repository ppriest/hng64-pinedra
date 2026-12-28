#!/bin/sh
# bench/mix_v33.cpp, on the PC: sh bench/build_mix.sh
cd "$(dirname "$0")/.."; mkdir -p build/mix; PATH=/e/msys64/mingw64/bin:$PATH; F="-std=gnu++17 -O2 -DNEC_PROFILE -Ibuild -Isrc/sound -w"
for f in nec_core v53 board l7a1045 logerror; do g++ $F -c -o build/mix/$f.o src/sound/$f.cpp & done; wait
g++ $F -static -o build/mix/mix_v33.exe bench/mix_v33.cpp build/mix/*.o
