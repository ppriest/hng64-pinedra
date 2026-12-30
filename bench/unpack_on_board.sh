#!/bin/sh
# On the MiSTer: sh unpack_on_board.sh <folder> <set.tgz ...>      Each set's ROM images into <folder>/<set>. In blocks of 4 MB: the card is mounted sync, and tar's own 10 KB took 1.2 MB/s
D=$(cd "$1" && pwd); shift; export D
for t in "$@"; do
    n=$(basename "$t" .tgz); mkdir -p "$D/$n"; a=$(date +%s)
    tar -xzf "$t" --wildcards '*.bin' --to-command='dd of="$D/$TAR_FILENAME" bs=4M iflag=fullblock 2>/dev/null' || exit 1
    echo "$n: $(du -m "$D/$n" | cut -f1) MB in $(($(date +%s) - a)) s"
done
