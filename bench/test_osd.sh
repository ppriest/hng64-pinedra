#!/bin/sh
# In WSL: every game's osd.txt through the tool; bbust2's places have to be those bench/test_port.c tries: sh bench/test_osd.sh
cd "$(dirname "$0")/.." || exit 1
M=$(mktemp); head -c 20480 /dev/zero > $M; bad=0
for g in sams64 sams64_2 fatfurwa buriki roadedge xrally bbust2; do
    m=$(PND_OSD_MEM=$M PND_OSD_FORCE=1 python3 standalone/pinedra_osd.py put ports/$g/osd.txt --rest standalone/osd/rest.txt | sed -n 's/^PND_OSD_MAP=//p')
    echo "$g: $m"; case "$m" in *service:*) ;; *) bad=1 ;; esac
done
grep -qF "\"PND_OSD_MAP=$m\"" bench/test_port.c || { echo "not bench/test_port.c's"; bad=1; }
rm -f "$M"; [ $bad = 0 ] && echo ok || { echo FAIL; exit 1; }
