#!/bin/sh
# The package for the G1 measurement: build/board/hng64-bench/, to copy to /media/fat/games/ on the MiSTer
cd "$(dirname "$0")/.."; O=build/board/hng64-bench; rm -rf $O; mkdir -p $O
cp build/arm/time_dyn $O/; cp bench/run_on_board.sh $O/run.sh
for w in ${*:-sams64-play sams64-attract sams64-load sams64_2-play sams64_2-attract fatfurwa-play buriki-play buriki-attract roadedge-play roadedge-attract xrally-play xrally-load bbust2-play bbust2-attract bbust2-load}; do
    tar -czf $O/$w.tgz -C work win-$w/state0.txt win-$w/state1.txt win-$w/io.txt win-$w/ram0.bin win-$w/events.bin roms-${w%-*}/prg.bin roms-${w%-*}/bios.bin &
done; wait; du -sh $O
