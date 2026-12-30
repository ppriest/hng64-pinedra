#!/usr/bin/env python3
"""The recorded inputs of work/ref-<set>/ref.bin (tools/ref.py) as bench/time_port reads them: python tools/inputs.py [set ...] -> work/port/<set>/inputs.bin, 16 bytes a
change: time in the I/O MCU's clocks (64 bits), 1 for IN or 2 for AN, number, value. No input changes again within 100 ms, as in bench/free_run.c"""
import struct, sys
import numpy as np
from pathlib import Path
REPO = Path(__file__).resolve().parent.parent
for g in sys.argv[1:] or ["sams64", "sams64_2", "fatfurwa", "buriki", "roadedge", "xrally", "bbust2"]:
    r = np.fromfile(REPO / f"work/ref-{g}/ref.bin", "<u4").reshape(-1, 3); a = r[:, 0]; r = r[(a & 3 == 3) & (a >> 2 & 63 != 0)]; held, out = {}, []
    for a, was, t in r.tolist():
        k = (a >> 2 & 63, a >> 8 & 255); t = (was + t) // 2 if was else 0
        if t: t = max(t, held.get(k, -800000) + 800000); held[k] = t
        out.append((t, *k, a >> 16 & 255))
    out.sort(key=lambda x: x[0]); (REPO / f"work/port/{g}/inputs.bin").write_bytes(b"".join(struct.pack("<qBBB5x", *x) for x in out)); print(g, len(out), "changes, the last at", round(out[-1][0] / 8e6), "s")
