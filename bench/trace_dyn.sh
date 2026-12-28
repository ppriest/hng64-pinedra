#!/bin/sh
# In WSL: sh bench/trace_dyn.sh <window ...>   what a warmed-up pass of a window executes in generated code: exact counts of ARM instructions by kind, and
# the misses of a model of the board's instruction caches (32 KB 4-way, 512 KB 8-way, nothing else in them). Needs bench/build_arm.sh first
cd "$(dirname "$0")/.."; mkdir -p build/trace; T=/tmp/hng64-trace-$$; mkdir -p $T
gcc -O2 -o $T/read bench/trace_read.c || exit 1
F="-O2 -marm -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -ffp-contract=off -frounding-math -DDYN_TRACE"
arm-linux-gnueabihf-gcc $F -static -o $T/run bench/time_dyn.c src/mips/dynarec.c $(for o in access machine replay_io stub_io interp replay; do echo build/arm/o/$o.o; done) -lm || exit 1
for w in $*; do (
    mkfifo $T/$w; $T/read $T/$w.code < $T/$w > build/trace/$w.txt & r=$!
    qemu-arm -one-insn-per-tb -d exec,nochain -dfilter 0x60000000+0x1000000 -D $T/$w $T/run 0 0 0 work/win-$w work/roms-${w%-*} > $T/$w.out 2> $T/$w.code; wait $r
) & done; wait; for w in $*; do echo "== $w"; cat build/trace/$w.txt; done; rm -rf $T
