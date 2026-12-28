#!/bin/sh
# On the MiSTer: sh /media/fat/games/hng64-bench/run.sh [windows]      (leaves the running core alone)
# Times the recompiler beside whatever is running, scheduled as the Pinedra games are, into result.txt here.
D=$(cd "$(dirname "$0")" && pwd); T=/tmp/hng64-bench; cd "$D" || exit 1
W=${*:-$(ls *.tgz | sed 's/\.tgz//')}
rm -rf $T; mkdir -p $T; cp time_dyn $T/ && chmod +x $T/time_dyn || exit 1
trap 'rm -rf $T' EXIT INT TERM
state() { echo "$1: core $(cat /tmp/CORENAME 2>/dev/null), load $(cat /proc/loadavg)"; top -bn1 2>/dev/null | sed -n '2p;5,9p'; }
{
  C=$(cat /tmp/CORENAME 2>/dev/null)
  echo "clock $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null)"; state before
  for w in $W; do
    (cd $T && tar -xzf "$D/$w.tgz") || exit 1
    # CPU 0 at FIFO 10 is the game thread's place. First with the caches emptied before each pass, then with what the pass before left in them
    (cd $T && echo "emptied: $(./time_dyn 0 10 1 win-$w roms-${w%-*} 2>&1)" && echo "kept: $(KEEP=1 COUNT=1 ./time_dyn 0 10 1 win-$w roms-${w%-*} 2>&1)")
    rm -rf $T/win-* $T/roms-*
  done
  state after
  [ "$C" = "$(cat /tmp/CORENAME 2>/dev/null)" ] && echo "same core throughout" || echo "THE CORE CHANGED DURING THE RUN: not valid"
} 2>&1 | tee "$D/result.txt"
