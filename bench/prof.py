#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reads prof.h's output: python bench/prof.py <file> <time_dyn> [blocks to list]   (in WSL, for its objdump)"""
import bisect, re, subprocess, sys, tempfile
lines = open(sys.argv[1]).read().splitlines(); top = int(sys.argv[3]) if len(sys.argv) > 3 else 4
syms = sorted((int(a, 16), n) for a, t, n in (l.split()[:3] for l in subprocess.run(["arm-linux-gnueabihf-nm", sys.argv[2]], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3) if t in "tTwW" and n[0] != "$")
total = 1; c = {}; blocks = []
def flush():
    if not blocks and not c: return
    print(f"{name}: {total} samples; {100 * sum(b[1] for b in blocks) / total:.1f}% in translated code")
    for n, k in sorted(c.items(), key=lambda x: -x[1])[:28]: print(f"   {100 * k / total:5.1f}% {n}")
    blocks.sort(key=lambda b: -b[1]); print("   blocks: " + ", ".join(f"{b[0]} {100 * b[1] / total:.1f}%" for b in blocks[:16]))
    for pc, k, host, code in blocks[:top]:
        with tempfile.NamedTemporaryFile(suffix=".bin") as f:
            f.write(b"".join(int(x.split(":")[0], 16).to_bytes(4, "little") for x in code)); f.flush()
            d = subprocess.run(["arm-linux-gnueabihf-objdump", "-D", "-b", "binary", "-marm", "--adjust-vma=0x" + host, f.name], capture_output=True, text=True).stdout.splitlines()
        d = [l for l in d if re.match(r"\s*[0-9a-f]+:\t", l)]
        print(f"  {pc}: {100 * k / total:.1f}%")
        for l, x in zip(d, code): n = int(x.split(":")[1]); print(f"    {100 * n / total:5.2f} {l.split(chr(9), 2)[2] if n * 2000 > 0 or True else ''}")
for l in lines:
    p = l.split()
    if not p: continue
    if p[0] == "profile": flush(); name, total, c, blocks = p[1], max(int(p[2]), 1), {}, []
    elif p[0] == "c":
        i = bisect.bisect(syms, (int(p[1], 16), "~")) - 1; n = syms[i][1] if i >= 0 else p[1]
        c[n] = c.get(n, 0) + int(p[2])
    elif p[0] == "b": blocks.append((p[1], int(p[2]), p[3], p[4:]))
flush()
