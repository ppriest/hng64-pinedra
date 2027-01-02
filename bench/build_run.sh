#!/bin/sh
# The whole CPU side with a check round it: sh bench/build_run.sh [name ...]. On the PC with the VR4300's interpreter -> build/<name>.exe, in WSL with the
# recompiler for the board and qemu-arm -> build/arm/<name>, static
cd "$(dirname "$0")/.."; python3 -c 1 2>/dev/null && P=python3 || P=python; mkdir -p build; $P src/sound/gen_fast.py build/nec_fast_ops.inc || exit 1
W="-Wall -Wextra -Wno-misleading-indentation"; WX="-Wall -Wno-sign-compare -Wno-unused"; M="src/mips/interp"; N="src/mips/access src/machine/machine"
if uname -s | grep -q Linux; then
    A="-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard"; C="arm-linux-gnueabihf-gcc -marm $A"; X="arm-linux-gnueabihf-g++ $A -fno-gcse"; O=build/arm/run; E=; T=build/arm; OPT=-O3; M="$M src/mips/dynarec"; G=-mgeneral-regs-only; XI=-marm
else PATH=/e/msys64/mingw64/bin:$PATH; C=gcc; X=g++; O=build/run; E=.exe; T=build; OPT=-O2; M="$M src/mips/run_interp"; G=; XI=; fi
mkdir -p $O; F="$OPT -g $W -ffp-contract=off -frounding-math"; FX="-std=gnu++17 -O2 $WX -Ibuild -Isrc/sound"; rm -f $O/failed
for f in $N; do $C $F $G -c -o $O/$(basename $f).o $f.c || touch $O/failed & done                                 # general registers only: see access.c
for f in $M src/machine/system src/host/link src/host/send bench/core_model src/port/input src/port/port src/sound/thread src/sound/resample; do $C $F -c -o $O/$(basename $f).o $f.c || touch $O/failed & done
for f in nec_core v53 board l7a1045 port; do $X $FX -c -o $O/snd_$f.o src/sound/$f.cpp || touch $O/failed & done
for f in src/io/iomcu src/io/tlcs870/*.cpp; do f=${f%.cpp}; $X -std=gnu++17 -O2 $XI $WX -Isrc/io/tlcs870 -c -o $O/io_$(basename $f).o $f.cpp || touch $O/failed & done
$C $F -Isrc/splash -Wno-double-promotion -c -o $O/gl.o src/splash/gl.c || touch $O/failed
wait; [ -e $O/failed ] && exit 1
for t in ${*:-check_run}; do S=bench/$t.c; [ $t = hng64 ] && S=src/port/main.c; $C $F -Isrc/splash -c -o $O/$t.main $S || exit 1       # hng64: the port itself, on Linux
    P=; [ $t = hng64 ] && { $C $F -Isrc/splash -Wno-double-promotion -c -o $O/$t.play src/splash/play.c || exit 1; $C $F -c -o $O/$t.overlay src/port/overlay.c || exit 1; $C $F -c -o $O/$t.tv src/host/tv.c || exit 1; P="$O/$t.play $O/$t.overlay $O/$t.tv"; }
    $X -static -o $T/$t$E $O/$t.main $P $O/*.o -lm -lpthread || exit 1; done
