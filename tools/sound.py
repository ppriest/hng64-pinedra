#!/usr/bin/env python3
"""The sound CPU's input from MAME, scripted play: python tools/sound.py [frames] [set ...] -> work/snd-<set>/ (tools/mame/sound.lua)"""
import os, shutil, subprocess, sys, time
from survey import MAME, REPO, ROMS, SETS
n, ps = sys.argv[1] if len(sys.argv) > 1 else "5400", []
for g in sys.argv[2:] or SETS:
    out = REPO / "work" / f"snd-{g}"
    if out.exists(): shutil.rmtree(out)
    out.mkdir(parents=True)
    env = dict(os.environ, CORE_OUT=out.as_posix(), CORE_TOOLS=(REPO / "tools/mame").as_posix(), CORE_END=n, CORE_PLAY="1")
    ps.append((g, out, time.time(), subprocess.Popen([str(MAME), g, "-nodebug", "-window", "-video", "none", "-sound", "none", "-skip_gameinfo", "-nothrottle",
        "-autoboot_delay", "0", "-autoboot_script", str(REPO / "tools/mame/sound.lua"), "-rompath", ROMS, "-nvram_directory", str(out / "nvram"),
        "-cfg_directory", str(out / "cfg")], cwd=MAME.parent, env=env, creationflags=0x08000000, stdout=open(out / "log.txt", "w"), stderr=subprocess.STDOUT)))
for g, out, t, p in ps: p.wait(); print(g, f"{time.time() - t:.0f} s", (out / "log.txt").read_text()[-160:].strip(), flush=True)
