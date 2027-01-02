# Hyper NeoGeo 64 for Pinedra

The seven games of SNK's Hyper NeoGeo 64 on a MiSTer (DE10-Nano). This is the ARM side: the board's processors (VR4300 at
100 MHz, V53A at 16 MHz, the I/O controller), its memory and its sound. The 2D and 3D graphics are in the FPGA, the
[Pinedra HyperNG64 core](https://github.com/pinedra-collection/pinedra-gpu-hng64), which this program needs and which needs an SDRAM module.

**A beta.** All seven sets start and run their attract mode on a MiSTer. No game has been played through.

| Set, by MAME's name | Game | Got as far as |
|---|---|---|
| `fatfurwa` | Fatal Fury - Wild Ambition | a fight |
| `buriki` | Buriki One | a match |
| `sams64` | Samurai Shodown 64 | a fight |
| `sams64_2` | Samurai Shodown 64 - Warriors Rage | a fight |
| `roadedge` | Roads Edge | a race |
| `xrally` | Xtreme Rally | attract mode |
| `bbust2` | Beast Busters - Second Nightmare | the game |

Known limits:

- A frame now and then comes late. `sams64_2` ran at 99.5% of the arcade's speed in attract mode and 99.8% in a fight, with the ARM at 800 MHz; the longest frame took 169 ms.
- Frames of about 100 ms while a game starts.
- Beast Busters aims by stick, D-pad or mouse. No light gun has been tried, and the core's border for a Sinden gun has no OSD line here yet.
- No network play between cabinets.

## Using it

No game data is here or in the core. The program reads images made from the player's own MAME sets; `tools/rom_images.py` makes them on a PC,
with MAME's source tree and the scripts of the core's repository.

F12 opens the OSD. Video > Analog video chooses 15 or 31 kHz. F9 shows the frame rate. The buttons of each game are in
`ports/<set>/buttons.txt`.

## Building

On Linux with `gcc-arm-linux-gnueabihf` and `g++-arm-linux-gnueabihf`:

```
sh bench/build_run.sh hng64
```

makes `build/arm/hng64`, linked statically.

## Documents

[docs/PLAN.md](docs/PLAN.md) has the design and what was measured, [docs/INTERFACE.md](docs/INTERFACE.md) the hand-over to the core,
[docs/MAME_KLUDGES.md](docs/MAME_KLUDGES.md) where it follows MAME without knowing the hardware.

## Licence

GPL 3 or later, with parts under other terms: [NOTICE.md](NOTICE.md).
