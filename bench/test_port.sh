#!/bin/sh
# bench/test_port: the inputs, and every set at once in real time, on the PC or in WSL under qemu-arm: sh bench/test_port.sh [frames]
cd "$(dirname "$0")/.."; mkdir -p build/log
if uname -s | grep -q Linux; then R="qemu-arm build/arm/test_port"; L=build/log/port-arm; else R=build/test_port.exe; L=build/log/port-pc; fi
S="sams64 sams64_2 fatfurwa buriki roadedge xrally bbust2"; $R inputs
for s in $S; do $R $s $* > $L-$s.log 2>&1 & done; wait
for s in $S; do cat $L-$s.log; done
