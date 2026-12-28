#!/bin/sh
# The sound programs, for Windows here, for the board in WSL (static): sh bench/build_sound.sh
cd "$(dirname "$0")/.."; F="-std=gnu++17 -O2 -Wall -Wno-sign-compare -Wno-unused-label -Wno-unused-function -Wno-unused-variable -Ibuild -Isrc/sound"
python3 -c 1 2>/dev/null && P=python3 || P=python; mkdir -p build/snd-arm build/snd-pc; $P src/sound/gen_fast.py build/nec_fast_ops.inc || exit 1
if uname -s | grep -q Linux; then C=arm-linux-gnueabihf-g++; F="$F -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -fno-gcse"; O=build/snd-arm; X=; L=-static
else C=E:/msys64/mingw64/bin/g++; PATH=/e/msys64/mingw64/bin:$PATH; O=build/snd-pc; X=.exe; L=-static; fi
for f in nec_core v53 board l7a1045 logerror; do [ -f src/sound/$f.cpp ] && $C $F -c -o $O/$f.o src/sound/$f.cpp & done; wait
for b in ${*:-fuzz_v33 fuzz_dsp sound}; do $C $F $L -o $O/$b$X bench/$b.cpp $O/*.o || exit 1; done
