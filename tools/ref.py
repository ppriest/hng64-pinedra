#!/usr/bin/env python3
"""Everything the VR4300 does outside RAM and ROM from power-on, scripted play: python tools/ref.py [frames] [set ...] -> work/ref-<set>/ (tools/mame/ref.lua),
and with `count` for the frames' place only what COUNT's sets read from the CPU's Count register (tools/mame/count.lua), about 100 s"""
import os, shutil, subprocess, sys, time
from survey import MAME, REPO, ROMS, SETS
COUNT = {"buriki": ("800C5D38", "t3")}      # the instruction after the read, the register; the other sets do not read it
n, ps = sys.argv[1] if len(sys.argv) > 1 else "5400", []
only, n = n == "count", "5400" if n == "count" else n
for g, count in [(g, c) for g in sys.argv[2:] or SETS for c in (False, True) if not (c and g not in COUNT) and (c or not only)]:
    out = REPO / "work" / (f"ref-{g}/count" if count else f"ref-{g}")
    if out.exists(): shutil.rmtree(out)
    out.mkdir(parents=True)
    env = dict(os.environ, CORE_OUT=out.as_posix(), CORE_TOOLS=(REPO / "tools/mame").as_posix(), CORE_END=n, CORE_PLAY="1")
    if count: env.update(COUNT_PC=COUNT[g][0], COUNT_REG=COUNT[g][1])
    ps.append((g, out, time.time(), subprocess.Popen([str(MAME), g] + (["-debug", "-debugger", "none"] if count else ["-nodebug"]) + ["-window", "-video", "none", "-sound", "none", "-skip_gameinfo", "-nothrottle",
        "-autoboot_delay", "0", "-autoboot_script", str(REPO / "tools/mame" / ("count.lua" if count else "ref.lua")), "-rompath", ROMS, "-nvram_directory", str(out / "nvram"),
        "-cfg_directory", str(out / "cfg")], cwd=MAME.parent, env=env, creationflags=0x08000000, stdout=open(out / "log.txt", "w"), stderr=subprocess.STDOUT)))
for g, out, t, p in ps: p.wait(); print(g, f"{time.time() - t:.0f} s", f"{sum(f.stat().st_size for f in out.glob('*.bin')) >> 10} KB", (out / "log.txt").read_text()[-160:].strip(), flush=True)
