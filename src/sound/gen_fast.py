#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The instruction bodies of nec/necinstr.hxx as labelled blocks for nec_fast.cpp: python src/sound/gen_fast.py <out>"""
import re, sys
from pathlib import Path
s = (Path(__file__).parent / "nec/necinstr.hxx").read_text()
# prefixes and REP, the rest rarely used or with calls of other handlers: MAME's own function does them
SLOW = {0x0f, 0x26, 0x2e, 0x36, 0x3e, 0x60, 0x61, 0x62, 0x64, 0x65, 0x6c, 0x6d, 0x6e, 0x6f, 0x9b, 0xc8, 0xd8, 0xf0, 0xf2, 0xf3, 0xf4}
SEGS = {0x17, 0x1f, 0x8e, 0xc5}                         # write DS0 or SS
CODE = {0x8e, 0x9a, 0xca, 0xcb, 0xcf, 0xea, 0xff}       # write PS
out, fast = [], set()
for m in re.finditer(r"^OP\(\s*0x([0-9a-f]{2}),\s*(\w+)\s*\)\s*\{", s, re.M):
    op, k, depth = int(m[1], 16), m.end(), 1
    if op in SLOW: continue
    while depth: depth += {"{": 1, "}": -1}.get(s[k], 0); k += 1
    fast.add(op)
    body = re.sub(r'\bm_ip\b', 'ip_', s[m.end():k - 1]).replace('(this->*s_GetEA[ModRM])()', 'EA(ModRM)')
    out.append(f"op_{op:02x}: {{ {body} }}{' SEGS_CHANGED;' if op in SEGS else ''}{' CODE_CHANGED;' if op in CODE else ''}{' ATTENTION;' if op in (0x17, 0x8e) else ''} goto next;\n")
def label(op): return "prefix_" + {0x26: "ds1", 0x2e: "ps", 0x36: "ss", 0x3e: "ds0"}[op] if op in (0x26, 0x2e, 0x36, 0x3e) else f"op_{op:02x}" if op in fast else "slow"
open(sys.argv[1], "w", newline="\n").write("#ifdef FAST_TABLE\n" + ",\n".join(", ".join(f"&&{label(o)}" for o in range(b, b + 8)) for b in range(0, 256, 8)) + "\n#else\n" + "".join(out) + "#endif\n")
