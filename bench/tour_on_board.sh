#!/bin/sh
# On the MiSTer: sh tour_on_board.sh <folder> <core.rbf> <seconds> <set ...>      port_on_board.sh for each set after a core load, without the start animation. SHOTS: seconds after the load for screenshots
D=$1; R=$2; S=$3; shift 3
for n in "$@"; do
    echo "== $n"; (a=0; for t in $SHOTS; do sleep $((t - a)); a=$t; echo screenshot >/dev/MiSTer_cmd; done) &
    PND_SPLASH=0 sh "$D/port_on_board.sh" "$n" "$D" "$R" "$S" </dev/null 2>&1; mv "$D/frames.txt" "$D/frames-$n.txt"; wait
done
