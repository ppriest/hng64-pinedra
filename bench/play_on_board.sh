#!/bin/sh
# On the MiSTer, in the folder of port_on_board.sh: sh play.sh <set>      loads the core, puts the game's OSD lines and runs it until another core is loaded, or it ends: then the menu
cd "$(dirname "$0")" || exit 1
echo "load_core $PWD/HyperNG64.rbf" >/dev/MiSTer_cmd; sleep 8
for v in $(python3 standalone/pinedra_osd.py put "ports/$1/osd.txt" --rest standalone/osd/rest.txt); do case "$v" in PND_OSD_[A-Z0-9_]*=*) export "$v" ;; esac; done
sh port_on_board.sh "$1" "$PWD" - 0; s=$?
[ "$(cat /tmp/CORENAME)" = "Pinedra HyperNG64" ] && echo "load_core /media/fat/menu.rbf" >/dev/MiSTer_cmd
exit $s
