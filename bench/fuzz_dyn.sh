#!/bin/sh
# In WSL: sh bench/fuzz_dyn.sh [cases] [seeds...]   parallel runs under qemu-arm (sh bench/build_sound.sh fuzz_dyn first)
cd "$(dirname "$0")/.."; n=${1:-20000}; [ $# -gt 0 ] && shift; S=${*:-1 2 3 4 5 6 7 8}
for s in $S; do timeout ${LIMIT:-600} qemu-arm build/snd-arm/fuzz_dyn $n $s > build/fuzz-dyn-$s.log 2>&1 || echo "exit $?" >> build/fuzz-dyn-$s.log & done; wait
for s in $S; do echo "seed $s: $(head -${LINES_EACH:-6} build/fuzz-dyn-$s.log)"; done
