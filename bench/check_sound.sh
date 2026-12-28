#!/bin/sh
# In WSL: sh bench/check_sound.sh [seconds]   all seven captures, the fast sound board against MAME's code, in parallel under qemu-arm
cd "$(dirname "$0")/.."; for d in work/snd-*/; do d=${d%/}; timeout ${LIMIT:-3000} qemu-arm build/snd-arm/sound check $d $1 > build/as-${d#*snd-}.log 2>&1 & done; wait; cat build/as-*.log
