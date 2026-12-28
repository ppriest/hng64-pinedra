#!/bin/sh
# Every captured window from its events.bin: interpreter and board against MAME, in parallel (bench/build.sh first)
cd "$(dirname "$0")/.."
for w in work/win-*/events.bin; do d=${w%/events.bin}; g=${d#*win-}; build/check_interp.exe $d work/roms-${g%-*} > $d/interp.log 2>&1 & done; wait
cat work/win-*/interp.log; echo "$(cat work/win-*/interp.log | grep -c ': MATCH') of $(ls -d work/win-*/ | wc -l) windows match"
