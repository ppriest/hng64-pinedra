#!/bin/sh
# bench/free_run on every set at once, on the PC or in WSL under qemu-arm: sh bench/free_run.sh [frames] [clock MHz] [sound step] [MCU step] [wait]
cd "$(dirname "$0")/.."; mkdir -p build/log
if uname -s | grep -q Linux; then R="qemu-arm build/arm/free_run"; L=build/log/free-arm; else R=build/free_run.exe; L=build/log/free-pc; fi
S="sams64 sams64_2 fatfurwa buriki roadedge xrally bbust2"
for s in $S; do $R $s $* > $L-$s.log 2>&1 & done; wait
for s in $S; do cat $L-$s.log; done
