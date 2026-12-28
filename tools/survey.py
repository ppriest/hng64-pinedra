#!/usr/bin/env python3
"""RUNS="play" for one run. Every hng64 set in MAME under tools/mame/survey.lua, attract and play: python tools/survey.py [frames] [set ...] -> work/survey-<set>-<run>/"""
import os, shutil, subprocess, sys, time
from pathlib import Path
REPO = Path(__file__).resolve().parent.parent
MAME = Path(os.environ.get("MAME", "C:/Emulation/Emulators/MAME/mame.exe"))
ROMS = os.environ.get("MAME_ROMPATH", "F:/Emulation/roms/MAME ROMs;F:/Emulation/roms/MAME ROMs 2")
SETS = ["sams64", "sams64_2", "fatfurwa", "buriki", "roadedge", "xrally", "bbust2"]
def main():
    n = sys.argv[1] if len(sys.argv) > 1 else "6000"
    ps = []
    for g in sys.argv[2:] or SETS:
        for run in os.environ.get("RUNS", "attract play").split():
            out = REPO / "work" / f"survey-{g}-{run}"
            if out.exists(): shutil.rmtree(out)
            out.mkdir(parents=True)
            env = dict(os.environ, CORE_OUT=out.as_posix(), CORE_TOOLS=(REPO / "tools/mame").as_posix(), CORE_END=n, CORE_SNAP=os.environ.get("SNAP", "1500"), CORE_PLAY="1" if run == "play" else "0")
            ps.append((g, run, out, time.time(), subprocess.Popen([str(MAME), g, "-nodebug", "-window", "-video", "none", "-sound", "none", "-skip_gameinfo",
                "-nothrottle", "-autoboot_delay", "0", "-autoboot_script", str(REPO / "tools/mame/survey.lua"), "-rompath", ROMS, "-snapshot_directory", str(out / "snap"),
                "-nvram_directory", str(out / "nvram"), "-cfg_directory", str(out / "cfg")], cwd=MAME.parent, env=env, creationflags=0x08000000,
                stdout=open(out / "log.txt", "w"), stderr=subprocess.STDOUT)))
    for g, run, out, t, p in ps: p.wait(); print(g, run, f"{time.time() - t:.0f} s", (out / "log.txt").read_text()[-160:].strip(), flush=True)

if __name__ == "__main__": main()
