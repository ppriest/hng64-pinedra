#!/bin/sh
# bench/check_run on every set at once, on the PC or in WSL under qemu-arm: sh bench/check_run.sh [frames] [set ...]
cd "$(dirname "$0")/.."; n=${1:-5400}; [ $# -gt 0 ] && shift; mkdir -p build/log
if uname -s | grep -q Linux; then R="qemu-arm build/arm/check_run"; L=build/log/arm; else R=build/check_run.exe; L=build/log/pc; fi
S=${*:-sams64 sams64_2 fatfurwa buriki roadedge xrally bbust2}
for s in $S; do $R $s $n > $L-$s.log 2>&1 & done; wait
for s in $S; do cat $L-$s.log; done
