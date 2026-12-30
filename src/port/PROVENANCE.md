# Where this comes from

- `main.c`, `port.c`, `port.h`: after Gradius IV's (`gradius4-pinedra/src/port/`): the start, the animation, the wait for the vblank, the statistics.
- `input.c`, `input.h`: its ring reader; what each input does is the MiSTer core's (`Arcade-HyperNG64_MiSTer`, `HyperNG64.sv` on `master`).
- `games.h`: written here; region sizes and flags from MAME's `src/mame/snk/hng64.cpp`.
- `overlay.c`, `overlay.h`: Gradius IV's, without the part that draws into the Voodoo's picture. `font.h` (from `tools/mkfont.py`): DejaVu Sans Bold, `LICENSE-DejaVu.txt`.
- `input.c`'s `axis`, `find_lines`: Gradius IV's (`3934aa2`).
