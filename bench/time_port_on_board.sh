#!/bin/sh
# On the MiSTer: sh time_port_on_board.sh [frames] [set ...]      bench/time_port on each, with CPU 0 for the game's thread alone. Leaves the running core as it is, and is heard over it.
# The programs and samples come from the packages of bench/pack.sh and bench/pack_sound.sh beside this folder. PROFILE=<set>: that one with samples from frame FROM on, into prof.txt
D=$(cd "$(dirname "$0")" && pwd); B=$D/../hng64-bench; T=/tmp/hng64-port; G=/tmp/hng64cg; N=${1:-3600}; [ $# -gt 0 ] && shift; cd "$D" || exit 1
back() { cd /; [ -d $G/game ] && { rmdir $G/game; echo -cpuset >$G/cgroup.subtree_control; umount $G; rmdir $G; }; rm -rf $T; }
trap back EXIT INT TERM
rm -rf $T; mkdir -p $T $G && cp time_port $T/ && chmod +x $T/time_port || exit 1
mount -t cgroup2 none $G && echo +cpuset >$G/cgroup.subtree_control && mkdir $G/game && echo threaded >$G/game/cgroup.type
echo 0 >$G/game/cpuset.cpus; echo 0 >$G/game/cpuset.cpus.exclusive; echo isolated >$G/game/cpuset.cpus.partition
C=$(cat /tmp/CORENAME 2>/dev/null); echo "core $C, clock $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null), the game's CPUs $(cat $G/game/cpuset.cpus.effective) $(cat $G/game/cpuset.cpus.partition), load $(cat /proc/loadavg)"
for s in ${*:-sams64 sams64_2 fatfurwa buriki roadedge xrally bbust2}; do
    mkdir -p $T/$s; P=$(ls $B/$s-play.tgz $B/$s-attract.tgz 2>/dev/null | head -1)
    tar -xzf "$P" -C $T/$s roms-$s && mv $T/$s/roms-$s/*.bin $T/$s/ && tar -xzOf "$B/../hng64-sound-bench/snd-$s.tgz" snd-$s/samples.bin >$T/$s/samples.bin && cp $s/*.bin $T/$s/ || { echo "$s: no files"; continue; }
    if [ "$PROFILE" = "$s" ]; then PROF=${FROM:-0} $T/time_port $s $T/$s $N $G/game 2>prof.txt; else $T/time_port $s $T/$s $N $G/game; fi
    rm -rf $T/$s
done
[ "$C" = "$(cat /tmp/CORENAME 2>/dev/null)" ] && echo "same core throughout" || echo "THE CORE CHANGED DURING THE RUN: not valid"
