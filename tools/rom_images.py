#!/usr/bin/env python3
"""What the port loads, from the MAME zips: python tools/rom_images.py [set ...] -> work/port/<set>/: prg.bin, bios.bin, samples.bin, iomcu.bin, nvram.bin where the
set has one, and video.bin: scrtile, sprtile, textures0 and verts on 1 MB boundaries, as src/port/games.h has them. The regions are built by the core repository's
scripts/rom_regions.py (HNG64_CORE), as MAME loads them. That needs MAME_SRC, MAME's source tree, and MAME_ROMPATH, the folder of the zips."""
import os, sys, zlib
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(os.environ.get("HNG64_CORE", "E:/MiSTer-Cores/Arcade-HyperNG64_MiSTer")) / "scripts"))
SETS, VIDEO, MB = ["sams64", "sams64_2", "fatfurwa", "buriki", "roadedge", "xrally", "bbust2"], ["scrtile", "sprtile", "textures0", "verts"], 1 << 20
def make(g):
    import rom_regions
    out = REPO / "work/port" / g; out.mkdir(parents=True, exist_ok=True); said = []
    class Nothing:                          # no copies of single regions
        def __truediv__(self, _): return self
        def exists(self): return False
        def mkdir(self, **_): pass
        def write_bytes(self, _): pass
    rom_regions.CACHE = Nothing()
    region = lambda n: rom_regions.region(g, n)
    for name, r, size in (("prg", "gameprg", 32 * MB), ("bios", "bios", MB // 2), ("samples", "l7a1045", 16 * MB), ("iomcu", "iomcu", 0x10000)):
        b = region(r); assert len(b) >= size, (g, r, len(b)); (out / f"{name}.bin").write_bytes(b[:size])
    try: b = region("nvram"); (out / "nvram.bin").write_bytes(b"".join(b[i:i + 4][::-1] for i in range(0, len(b), 4)))      # the file has the words the other way round
    except SystemExit: pass
    with open(out / "video.bin", "wb") as f:
        for r in VIDEO:
            b = region(r); said.append(f"{r} {len(b) >> 20}"); f.write(b); f.write(bytes(-len(b) % MB))
        said.append(f"video.bin {f.tell() >> 20} MB")
    old = REPO / f"work/roms-{g}"
    for n in ("prg", "bios"):               # MAME's own memory, where it was dumped
        if (old / f"{n}.bin").exists(): said.append(f"{n} {'=' if zlib.crc32((old / f'{n}.bin').read_bytes()) == zlib.crc32((out / f'{n}.bin').read_bytes()) else 'NOT AS IN'} MAME")
    for d, n in ((f"work/snd-{g}", "samples"), (f"work/ref-{g}", "iomcu"), (f"work/ref-{g}", "nvram")):
        a, b = REPO / d / f"{n}.bin", out / f"{n}.bin"
        if a.exists(): said.append(f"{n} {'none' if not b.exists() else '=' if a.read_bytes() == b.read_bytes() else 'NOT AS IN'} MAME")
    return f"{g}: " + ", ".join(said)
if __name__ == "__main__":
    with ProcessPoolExecutor(4) as p:
        for s in p.map(make, sys.argv[1:] or SETS): print(s, flush=True)
