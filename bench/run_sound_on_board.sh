#!/bin/sh
# On the MiSTer: sh /media/fat/games/hng64-sound-bench/run.sh [sets]      (leaves the running core alone)
# PROFILE=snd-<set>: also samples one more run of that set, into prof.txt
# Times the sound board on CPU 1 at nice -10, beside Main, into result.txt here. One run at a time: two would share the CPU.
D=$(cd "$(dirname "$0")" && pwd); T=/tmp/hng64-sound-bench; cd "$D" || exit 1
W=${*:-$(ls *.tgz | sed 's/\.tgz//')}
rm -rf $T; mkdir -p $T; cp sound* $T/ && chmod +x $T/sound* || exit 1
trap 'rm -rf $T' EXIT INT TERM
state() { echo "$1: core $(cat /tmp/CORENAME 2>/dev/null), load $(cat /proc/loadavg)"; top -bn1 2>/dev/null | sed -n '2p;5,9p'; }
{
  C=$(cat /tmp/CORENAME 2>/dev/null)
  echo "clock $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null)"; state before
  for w in $W; do
    (cd $T && tar -xzf "$D/$w.tgz" && echo "interpreter: $(NODYN=1 CPU=1 ./sound time $w 2>&1)" && CPU=1 ./sound time $w 10) || echo "$w FAILED"
    rm -rf $T/snd-*
  done
  state after
  [ "$C" = "$(cat /tmp/CORENAME 2>/dev/null)" ] && echo "same core throughout" || echo "THE CORE CHANGED DURING THE RUN: not valid"
  if [ -n "$PROFILE" ]; then cd $T && tar -xzf "$D/$PROFILE.tgz" && PROF=1 CPU=1 ./sound time $PROFILE 2> "$D/prof.txt"; fi
} 2>&1 | tee "$D/result.txt"
