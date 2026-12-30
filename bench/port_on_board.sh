#!/bin/sh
# On the MiSTer: sh port_on_board.sh <set> <folder with the program and the sets' folders> <core.rbf, or - for the one loaded> [seconds] [more options of hng64]
# The port on its core. CPU 0 belongs to the game's thread alone; Linux, Main and the sound have CPU 1.
N=$1; D=$2; R=$3; S=${4:-60}; if [ $# -gt 4 ]; then shift 4; else shift $#; fi; G=/tmp/hng64cg
back() { [ -d $G/game ] && { rmdir $G/game; echo -cpuset >$G/cgroup.subtree_control; umount $G; rmdir $G; }; }
trap back EXIT INT TERM
[ "$R" = - ] || { echo "load_core $R" >/dev/MiSTer_cmd; sleep 10; }
mkdir -p $G && mount -t cgroup2 none $G && echo +cpuset >$G/cgroup.subtree_control && mkdir $G/game && echo threaded >$G/game/cgroup.type
echo 0 >$G/game/cpuset.cpus; echo 0 >$G/game/cpuset.cpus.exclusive; echo isolated >$G/game/cpuset.cpus.partition
echo "core $(cat /tmp/CORENAME); the game's CPUs $(cat $G/game/cpuset.cpus.effective), $(cat $G/game/cpuset.cpus.partition)"
"$D/hng64" "$N" "$D/$N" -g $G/game -t "$S" -l "$D/frames.txt" "$@"; echo "ended with $?"
