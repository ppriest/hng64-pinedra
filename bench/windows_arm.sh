#!/bin/sh
# In WSL: every captured window through check_dyn under qemu-arm, in short and in whole-window chunks, 16 at a time
cd "$(dirname "$0")/.."
for w in work/win-*/events.bin; do d=${w%/events.bin}; for c in 997 100000000; do echo $d $c; done; done |
    xargs -P 16 -L 1 sh -c 'g=${0#*win-}; qemu-arm build/arm/check_dyn $0 work/roms-${g%-*} $1 > $0/dyn-$1.log 2>&1'
cat work/win-*/dyn-*.log | grep -v ": MATCH,"; echo "$(cat work/win-*/dyn-*.log | grep -c ': MATCH,') of $(ls work/win-*/dyn-*.log | wc -l) runs match, MAME's end too"
