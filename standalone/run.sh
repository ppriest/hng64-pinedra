#!/bin/sh
# run.sh <game>: the game on the HyperNG64 core, which is loaded already. CPU 0 is the game's alone; Linux, MiSTer and the sound have CPU 1.
# Ends with 0 after the OSD's Quit, with 75 when the core went away.
cd "$(dirname "$0")" || exit 1
G=/tmp/hng64cg
[ -f "roms/$1/prg.bin" ] || { echo "no ROM images in $PWD/roms/$1"; exit 1; }
before() {
    for p in $(pidof hng64 2> /dev/null); do
        case "$(readlink "/proc/$p/exe")" in */hng64 | *"/hng64 (deleted)") echo "$p" ;; esac
    done
}
back() { if [ -d $G/game ]; then rmdir $G/game; echo -cpuset >$G/cgroup.subtree_control; umount $G; rmdir $G; fi; }
# a game from before has lost its core and leaves by itself
i=0; while [ -n "$(before)" ] && [ $i -lt 25 ]; do sleep 0.2; i=$((i + 1)); done
[ -z "$(before)" ] || { kill $(before); sleep 1; }
i=0; while [ -d $G/game ] && [ $i -lt 15 ]; do sleep 0.2; i=$((i + 1)); done
back 2> /dev/null
trap back EXIT
trap 'kill "$game" 2> /dev/null' INT TERM
mkdir -p $G && mount -t cgroup2 none $G && echo +cpuset >$G/cgroup.subtree_control && mkdir $G/game && echo threaded >$G/game/cgroup.type
echo 0 >$G/game/cpuset.cpus; echo 0 >$G/game/cpuset.cpus.exclusive; echo isolated >$G/game/cpuset.cpus.partition
# the OSD's Quit line, which the core hides until it is told. From interface level 22 on the same bit hides the Video page, as Pinedra Collection has those settings:
# there the page stays, and a game is left by loading another core
[ $(($(devmem 0x310000c0 32) & 0xffff)) -ge 22 ] || { devmem 0x31000060 32 1; devmem 0x31000064 32 0x45444948; }
./hng64 "$1" "$PWD/roms/$1" -g $G/game &
game=$!; wait $game; code=$?
while kill -0 $game 2> /dev/null; do wait $game; code=$?; done
exit $code
