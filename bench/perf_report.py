#!/usr/bin/env python3
"""python bench/perf_report.py <folder of perf_on_board.py's files> [set[=vblank] ...]: attract mode against play, from each run's frames. vblank: where the pictures show the game itself

speed: frames a vblank, 100% is the arcade's. A frame's time is the game thread's own. late: frames that took more than a vblank. In sections of 10 s, the worst one's speed"""
import re, sys
from pathlib import Path
import numpy as np
ask = dict((x.split("=") + [0])[:2] for x in sys.argv[2:]); W = Path(sys.argv[1]); VB = 1000 / 61.65; BOOT = 1500
print(f"{'set':9}{'part':9}{'seconds':>8}{'speed':>8}{'worst 10 s':>11}{'late':>7}{'p50 ms':>8}{'p95':>7}{'p99':>7}{'max':>7}{'3D late':>9}")
for f in sorted(W.glob("*.frames")):
    if ask and f.stem not in ask: continue
    a = np.loadtxt(f, dtype=np.int64); play = int(re.search(r"play from vblank (\d+)", (W / (f.stem + ".log")).read_text()).group(1))
    at = np.cumsum(1 + a[:, 3]) - 1                     # the vblank at which a frame ended
    for part, lo, hi in (("attract", BOOT, play), ("play", int(ask.get(f.stem, 0)) or play + 300, at[-1] + 1)):
        k = (at >= lo) & (at < hi); s = a[k]; t = s[:, 0] / 1e6; v = at[k]; n = hi - lo
        tens = [((v >= x) & (v < x + 616)).sum() / 6.16 for x in range(lo, hi - 615, 308)]
        print(f"{f.stem:9}{part:9}{n * VB / 1000:8.0f}{100 * len(s) / n:7.1f}%{min(tens):10.1f}%{(s[:, 3] > 0).sum():7}{np.percentile(t, 50):8.2f}{np.percentile(t, 95):7.2f}{np.percentile(t, 99):7.2f}{t.max():7.1f}{s[-1, 5] - s[0, 5]:9}")
