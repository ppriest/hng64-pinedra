#!/bin/sh
# The package for the G2 measurement: build/board/hng64-sound-bench/, to copy to /media/fat/games/ on the MiSTer
cd "$(dirname "$0")/.."; O=build/board/hng64-sound-bench; rm -rf $O; mkdir -p $O
cp build/snd-arm/sound $O/; cp bench/run_sound_on_board.sh $O/run.sh
for g in ${*:-sams64 sams64_2 fatfurwa buriki roadedge xrally bbust2}; do
    tar -czf $O/snd-$g.tgz -C work snd-$g/sound.txt snd-$g/sndram-0.bin snd-$g/samples.bin &
done; wait; du -sh $O
