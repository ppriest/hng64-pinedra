#!/usr/bin/env python3
"""Main CPU load and traffic a frame from tools/survey.py's runs, frames 1500 on: python tools/survey_report.py [set ...]

Load is the share of PC samples outside the game's wait loops, of MAME's 50 MHz VR4300 (one clock most instructions,
no cache or bus waits). The wait loops were found by the hottest addresses and read in a disassembly."""
import csv, sys
from collections import Counter
from pathlib import Path
import numpy as np
W = Path(__file__).resolve().parent.parent / "work"
IDLE = {  # inclusive ranges: the wait for the vblank handler's flag, and what is polled inside it
    "sams64": [(0x800c1d34, 0x800c1dac), (0x800c1dc8, 0x800c1ddc), (0x800c3594, 0x800c3610)],
    "sams64_2": [(0x80102f94, 0x80103018), (0x80103030, 0x80103044), (0x80102018, 0x80102094)],
    "fatfurwa": [(0x800746a8, 0x800746e0), (0x8006811c, 0x8006812c)],      # draws random numbers while it waits
    "buriki": [(0x800080f0, 0x800080f8)], "roadedge": [(0x800389f0, 0x800389f8)],
    "xrally": [(0x800136d8, 0x800136e0)], "bbust2": [(0x80012fc0, 0x80012fc8)]}
FR = 50e6 / 61.65
q = lambda v, p: np.percentile(v, p)
def main():
    print("load, % of 50 MHz: p50 p95 p99 max | over two frames p99 max | full frames (>=98%) and longest run")
    for g in sys.argv[1:] or IDLE:
        for run in ("attract", "play"):
            d = W / f"survey-{g}-{run}"; load = []
            for l in open(d / "pcs.txt"):
                w = l.split()
                if int(w[0]) < 1500 or len(w) < 20: continue
                n = sum(not any(a <= int(p, 16) <= b for a, b in IDLE[g]) for p in w[1:]); load.append(100 * n / (len(w) - 1))
            a = np.array(load); two = (a[1:] + a[:-1]) / 2; full = a >= 98; best = cur = 0
            for f in full: cur = cur + 1 if f else 0; best = max(best, cur)
            print(f"{g:9}{run:8} {q(a,50):5.0f}{q(a,95):5.0f}{q(a,99):5.0f}{a.max():5.0f} |{q(two,99):5.0f}{two.max():5.0f} |{full.sum():5}{best:4}   p95 {q(a,95)/100*FR/1e3:4.0f} K instructions")
    print("\nper frame p50/p95/max from frame 1500")
    for g in sys.argv[1:] or IDLE:
        for run in ("attract", "play"):
            r = [x for x in csv.DictReader(open(W / f"survey-{g}-{run}" / "iface.csv")) if int(x["frame"]) >= 1500]
            c = lambda *k: np.array([sum(int(x[i]) for i in k) for x in r])
            out = {"video bytes": c("spr_b", "sreg_b", "vram_b", "vreg_b", "pal_b", "tc_b", "clr_b"), "3D bytes": c("dl_b", "fbc_b"),
                   "uploads": c("dlup_w"), "video reads": c("spr_r", "vram_r", "pal_r", "tc_r", "vreg_r", "sreg_r"), "3D reads": c("dl_r", "dlv_r", "fbc_r", "dlup_r"),
                   "3D buffer": c("fb_r", "fb_w"), "vreg writes": c("vreg_w"), "other I/O": c("sys_r", "sys_w", "irqc_r", "irqc_w", "dp_r", "dp_w", "scom_r", "scom_w", "com_r", "com_w", "nvram_r", "nvram_w", "rtc_r", "dmac_w"),
                   "sound RAM bytes": c("sram_b")}
            print(f"{g:9}{run:8}", "; ".join(f"{k} {q(v,50):.0f}/{q(v,95):.0f}/{v.max()}" for k, v in out.items()))

if __name__ == "__main__": main()
