#!/usr/bin/env python3
"""Reference traces of the VR4300 from MAME: python tools/windows.py [set[-window] ...]   (parallel; all sets without arguments)

work/win-<set>-<window>/ has the start and end state and RAM and the device accesses; tools/mame/window.lua says what. The trace itself is
about 1.1 KB an instruction, so it goes to $HNG64_RAW (default: the temp directory)/<window>/, is checked with
build/check_interp.exe (bench/build.sh) as soon as it is complete, and stays only if that fails. work/roms-<set>/ gets the program ROMs."""
import os, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from survey import MAME, REPO, ROMS
RAW = Path(os.environ.get("HNG64_RAW", Path(tempfile.gettempdir()) / "hng64-raw"))
# first frame, frames, scripted play. attract and play: the start of the busiest three frames that are not full; load: full ones, by tools/survey_report.py's load
WIN = {
    "sams64":   {"attract": (2400, 2, 0), "play": (5400, 2, 1), "load": (4764, 2, 1)},
    "sams64_2": {"attract": (4900, 2, 0), "play": (3894, 2, 1)},
    "fatfurwa": {"attract": (5487, 2, 0), "play": (4933, 2, 1), "load": (1611, 2, 1)},
    "buriki":   {"attract": (1768, 2, 0), "play": (1502, 2, 1), "load": (1597, 2, 1)},
    "roadedge": {"attract": (5040, 2, 0), "play": (4329, 2, 1)},
    "xrally":   {"attract": (4793, 2, 0), "play": (5057, 2, 1), "load": (5042, 2, 1)},
    "bbust2":   {"attract": (3244, 2, 0), "play": (1593, 2, 1), "load": (1684, 2, 1)}}
for g, w in WIN.items():
    w["reset"] = (0, 1, 0)
    if not g.startswith("sams64"): w["dma"] = (69, 2, 0)            # the BIOS copies the program; in sams64 and sams64_2 the reset window has it

def mame(g, out, **env):
    e = dict(os.environ, CORE_OUT=out.as_posix(), CORE_TOOLS=(REPO / "tools/mame").as_posix(), **{k: str(v) for k, v in env.items()})
    return subprocess.Popen([str(MAME), g, "-debug", "-debugger", "none", "-nowindow", "-video", "none", "-sound", "none", "-skip_gameinfo",
        "-nothrottle", "-autoboot_delay", "0", "-autoboot_script", str(REPO / "tools/mame/window.lua"), "-rompath", ROMS,
        "-nvram_directory", str(out / "nvram"), "-cfg_directory", str(out / "cfg")], cwd=MAME.parent, env=e, creationflags=0x08000000,
        stdout=open(out / "log.txt", "w"), stderr=subprocess.STDOUT)

if __name__ == "__main__":
    want = [(g, w) for g in WIN for w in WIN[g] if not sys.argv[1:] or g in sys.argv[1:] or f"{g}-{w}" in sys.argv[1:]]
    def run(job):
        g, w = job; t = time.time()
        if w == "roms": d = REPO / "work" / f"roms-{g}"; d.mkdir(parents=True, exist_ok=True); p = mame(g, d, CORE_ROMS=d.as_posix(), CORE_FROM=0, CORE_FRAMES=1)
        else:
            d, raw = REPO / "work" / f"win-{g}-{w}", RAW / f"{g}-{w}"
            for x in (d, raw):
                if x.exists(): shutil.rmtree(x)
                x.mkdir(parents=True)
            f, n, play = WIN[g][w]; p = mame(g, d, CORE_RAW=raw.as_posix(), CORE_FROM=f, CORE_FRAMES=n, CORE_PLAY=play)
        while p.poll() is None:
            time.sleep(1)
            if "[LUA ERROR]" in (d / "log.txt").read_text() or time.time() - t > 1800: p.kill()
        ok = any(k in (d / "log.txt").read_text() for k in ("WINDOW_OK", "ROMS_OK")); tr = RAW / f"{g}-{w}" / "trace.tr"
        took = f"{time.time() - t:.0f} s"
        if ok and tr.exists():
            c = subprocess.run([str(REPO / "build/check_interp.exe"), str(d), str(REPO / f"work/roms-{g}"), str(tr)], capture_output=True, text=True)
            ok = c.returncode == 0; (d / "check.txt").write_text(c.stderr + c.stdout); took += "; " + (c.stderr + c.stdout).strip()
            if ok: tr.unlink()
        print(f"{g}-{w}: {'ok' if ok else 'FAILED, see ' + str(d)}, {took}", flush=True)
        return ok
    roms = [(g, "roms") for g in WIN if g in {g for g, _ in want} and not (REPO / "work" / f"roms-{g}" / "prg.bin").exists()]
    with ThreadPoolExecutor(16) as ex: sys.exit(not all(list(ex.map(run, roms + want))))
