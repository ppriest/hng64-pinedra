#!/usr/bin/env python3
"""What the busy code is made of, whether it changes, and where in the frame the uploads and video register writes fall: python tools/census.py"""
import struct
from collections import Counter
import numpy as np
from survey_report import IDLE, W
L64 = {24:"daddi",25:"daddiu",26:"ldl",27:"ldr",55:"ld",63:"sd",44:"sdl",45:"sdr"}
S64 = {20,22,23,28,29,30,31,44,45,46,47,52+4,58,59,56,60,62,63}
def cls(x):
    op, fn = x >> 26, x & 63
    if op in (55, 63, 26, 27, 44, 45): return "64-bit load/store"
    if op in (24, 25) or (op == 0 and fn in S64): return "64-bit arithmetic"
    if op == 17 or op in (49, 53, 57, 61): return "FPU"
    if op == 16: return "COP0"
    if op == 47: return "CACHE"
    if op == 0 and fn in (24, 25, 26, 27): return "mult/div"
    if op in range(32, 48): return "load/store"
    if op in (1, 2, 3, 4, 5, 6, 7, 20, 21, 22, 23) or (op == 0 and fn in (8, 9)): return "branch"
    return "32-bit arithmetic"
for g in IDLE:
    H = Counter(); d = W / f"survey-{g}-play"
    for l in open(d / "pcs.txt"):
        w = l.split()
        if int(w[0]) >= 1500: H.update(int(p, 16) for p in w[1:])
    for p in list(H):
        if any(a <= p <= b for a, b in IDLE[g]): del H[p]
    T = sum(H.values()); D = {f: (d / f"ram_{f}.bin").read_bytes() for f in (3000, 4500, 6000)}
    ram = D[4500]; C = Counter()
    for p, n in H.items():
        if 0x80000000 <= p < 0x81000000: C[cls(struct.unpack_from(">I", ram, p & 0xfffffc)[0])] += n
        else: C[f"outside RAM"] += n
    fmt = Counter()
    for p, n in H.items():
        if 0x80000000 <= p < 0x81000000:
            x = struct.unpack_from(">I", ram, p & 0xfffffc)[0]
            if x >> 26 == 17 and (x >> 21) & 31 in (16, 17): fmt["single" if (x >> 21) & 31 == 16 else "double"] += n
            if x >> 26 in (53, 61): fmt["ldc1/sdc1"] += n
    words = np.frombuffer(ram, ">u4"); ends = np.flatnonzero(words == 0x03e00008) + 2   # after jr ra and its delay slot
    F = Counter()
    for p, n in H.items():
        if 0x80000000 <= p < 0x81000000: F[int(np.searchsorted(ends, (p & 0xffffff) >> 2, "right"))] += n
    top = [n for _, n in F.most_common()]; cum = np.cumsum(top) / T
    print(f"{g:9} FPU {dict(fmt)}; functions sampled {len(top)}, top 5 / 10 / 20: " + " / ".join(f"{100*cum[min(k, len(cum)) - 1]:.0f}%" for k in (5, 10, 20)))
    pages = {(p & 0xffffff) >> 12 for p in H if 0x80000000 <= p < 0x81000000}
    ch = sum(D[3000][a << 12:(a + 1) << 12] != D[6000][a << 12:(a + 1) << 12] for a in pages)
    print(f"{g:9}", ", ".join(f"{k} {100*n/T:.1f}%" for k, n in C.most_common()), f"| code pages {len(pages)}, changed between frames 3000 and 6000: {ch}")
# survey.lua logs the time since the screen's vblank. Its start is line 464 where the window is 448 lines from line 16 (all but fatfurwa: 432), the interrupt is at 448
print("\nlines of 528 after the vblank interrupt: p5 / p50 / p95 / p99")
for g in IDLE:
    E = {"dlup": [], "vreg": []}
    for l in open(W / f"survey-{g}-play" / "events.txt"):
        f, k, v, _ = l.split()
        if int(f) >= 1500: E[k].append((float(v) * 528 + (20 if g == "fatfurwa" else 36)) % 528 - 20)
    print(f"{g:9}", "; ".join(f"{'uploads' if k == 'dlup' else 'video registers'} " + " / ".join(f"{x:.0f}" for x in np.percentile(v, (5, 50, 95, 99))) + f", past line 80: {100*np.mean(np.array(v) >= 80):.0f}%" for k, v in E.items() if v))
