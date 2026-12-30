# The interface between the ARM and the core

Pinedra's control block, command ring, fences and input ring, as Gradius IV uses them (`gradius4-pinedra/docs/INTERFACE.md`). This file has only what
differs. The ARM's end is `src/host/`; `bench/core_model.c` is a model of the core's. What the core itself takes is in its `docs/HOST_PORT.md`, branch `pinedra`.

![One frame between the ARM and the FPGA](frame.svg)

## Memory map

| Range | Written by | Use |
|---|---|---|
| 0x3100_0000, 64 KB | both | Control block |
| 0x3180_0000, 1 MB | ARM | Command ring |
| 0x3200_0000, 16 MB | ARM | Data the commands copy from, a buffer a frame. Worst frame measured: 571 KB |
| 0x3300_0000, up to 176 MB | ARM, at the start | Tiles, sprites, textures, vertices, packed per set. Largest set: 168 MB (`sams64_2`) |
| 0x3E00_0000 to 0x3F1F_FFFF | core | Blocked textures, depth plane, two colour planes: where they are today |

Program ROM, BIOS, sound samples, main RAM and sound RAM are in the ARM program's own memory, at most 67 MB.

## Commands

`NOP`, `FENCE`, `COPY` (0x80) and `WRITE` (0x81) as in Gradius IV; `COPY`'s DDR3 address is 8-aligned. `READ` (0x82) is not implemented: nothing needs it. New:

| Opcode | Name | Words | Content |
|---|---|---|---|
| 0x83 | `LINE` | 2 | Word 1: [31:16] frame, [8:0] line. Holds the ring until the video starts to render that line of that frame. **What follows shows from the line after it.** Goes on at once if it has passed |
| 0x84 | `VBLANK` | 2 | Word 0: [16] the game's clear bit (tcram 0x50 bit 16); word 1: [15:0] frame. Holds the ring until that vblank, then takes the sprite list's snapshot and, with bit 16, ends the 3D frame. Late: done at the next vblank, and the old picture stays |

| Target | What | Game address |
|---|---|---|
| 0 | Sprite list | 0x20000000 |
| 1 | Sprite registers | 0x20010000 |
| 2 | Video registers | 0x20190000 |
| 3 | Palette | 0x20200000 |
| 4 | Transition control (tcram) | 0x20208000 |
| 5 | Tile VRAM, in SDRAM | 0x20100000 |
| 6 | Display list; its upload word queues it | 0x20300000 |
| 7 | 3D control: buffer registers, texture wrap | 0x30000000 |
| 8 | Set-up: region addresses and sizes, per-game flags. Comes first and ends with go | - |

- **Frames** are the core's vblanks since power-up, 16 bits: the frame on screen after vblank N is N.

- `WRITE`'s target field has four bits; `arm_host.sv` uses three and is widened.
- The sprite clear registers (0x2000D800, 0x2000E400) are worked out on the ARM and sent as target 0 writes.
- **A picture is a vblank behind the game.** The game's frame after vblank N is the picture after N + 1: its `VBLANK` at the end carries N + 2, and the one before it, N + 1, holds its
  writes back until then. So the core has all of a picture's writes before it draws any of it. Sent live, `fatfurwa`'s vblank work reached the core 4.0 ms after the vblank, and the
  picture starts after 2.9: its top showed the layers of the picture before. `sams64` and `sams64_2` are two vblanks behind (`depth` in `src/port/games.h`): every second frame of
  theirs takes 23.5 ms on the ARM.
- **A picture goes out whole**, when the game's frame ends (`send_picture`). At a vblank for which there is none, because a frame takes longer or the game is paused, the last one is sent
  again (`send_again`): what its memories held at its top, then its splits. Without that the core draws all of it with the registers of its last lines. Then a `VBLANK` that ends nothing
  holds back what follows (`send_gate`).
- **A frame that is ready only while the last picture is shown again is not shown.** Its 3D and sprites go before its `VBLANK`, its 2D after it, without the splits, and the next frame's on top.
- For `bench/core_model.c` only, and not looked at by the core: `VBLANK` word 0 bit 17 (no picture of the game ends) and bit 18 (the frame is not shown), and in a one-word 0 bit 0 (the last
  picture again) and bit 1 (a new one after that).
- **Order.** The sender gathers writes and sends each word once, with its last value. As in MAME, a picture is drawn with the memory as it is at its end, and only a video register
  that changes splits it: the lines above are drawn with what was there before. The writes before the split go first, then `LINE` with the line before the change, then
  the register. A frame without a split has no `LINE`. 3D commands do not depend on the scan line.
- tcram's size word (0x08) takes the window as it is written, so it is sent at once, after the word before it.
- Writes to the sprite list are sent at the vblank, which is when it is read.
- The queue of 32 uploads stays in the core. When it is full the ring waits, not the game.

## Control block

Pinedra's words as in Gradius IV, with this core's own tag at 0x10, "PH64" (0x34364850). The core's own words:

| Offset | Written by | Content |
|---|---|---|
| 0x8000 | core | [15:0] `VBLANK` commands done; [31:16] 3D frames ended; [47:32] 3D frames finished; [63:48] uploads finished |
| 0x8008 | core | [15:0] vblanks at which the 3D was late; [31:16] `LINE` commands that came late; from the core's `f43a939` on [47:32] picture lines whose drawing began late, [63:48] picture lines not drawn, which show an older one |

- The ARM may run while "3D frames ended" is at most one ahead of "finished", and else waits at the vblank.
- The two late counts are the measure of gates G3 and G4 on the board.
- The vblank count at 0x2008 is the video's own, 61.65 Hz.

## Inputs

Pads, keys, mouse and OSD options arrive through the input ring and 0x2010 (`src/port/input.c`). The ARM feeds them to the I/O MCU's ports, and the MCU's program
passes them to the game as on the board. MAME's sets have no DIP switches of the game's own.

| Input ring | Content |
|---|---|
| Types 3, 5, 7 | Buttons of pads 1, 2, 3, in Pinedra's order: 0-3 right, left, down, up; 4 A; 5 B; 6 X; 7 Y; 8 L; 9 R; 10 Select; 11 Start; 12 L2; 13 R2; 14 L3; 15 R3 |
| Types 4, 6, 8 | Sticks of pads 1, 2, 3: [7:0] x, [15:8] y, [16] the right one |
| Types 1, 2 | Keys, mouse |

| OSD status | Content |
|---|---|
| 62, 63 | Service Mode, Quit to Pinedra Collection: a change of the bit |

Pads 2 and 3 have no right stick. Service and Test are on the keyboard and the OSD only.

Beast Busters' three guns aim as Zombie Raid's in the Seta core and Teraburst's in Gradius IV's port. The D-pad moves a gun 10 of 256 a frame. The left stick's tilt
is a place on the screen, and at its end (96 of 127) the stick is a D-pad; let go, the gun stays. MiSTer can press the D-pad's directions too, from about half the stick's way on,
where its mapping has them on the stick: those are left out while the stick points the same way. The mouse moves gun 1 by 1 a count, its left, right and middle buttons are
trigger, pump and bomb. The game draws its own sights. With OSD lines of the game's own (`ports/<set>/osd.txt`, which `standalone/pinedra_osd.py` puts over the core's
from interface level 22 on, with `standalone/osd/rest.txt` behind them, and tells the program by `PND_OSD_MAP`) `stick1` to `stick3` choose Auto, Aim or D-pad and `mouse` whose gun it moves: P1, P2, P3, Off. `service` is then found there too. The VR4300 runs at 100 MHz; the core's own CPU line (bit 25) is not read. A light gun
that MiSTer sees as a stick needs Aim. No light gun has been tried.

The performance overlay (`src/port/overlay.c`, F9 or `PND_HUD=1`) needs the core's panel: 0x8014 bit 0 says the core has it, as from `3d68342` on, 0x8010 takes its address. On a core without it nothing is shown.

What a button does goes by the kind of game (`LAYOUT` in `src/port/input.c`):

| | A, B, X, Y | L, R | L2, R2, L3 | Select, Start |
|---|---|---|---|---|
| Fighting games | Buttons 1-4 | Pause, - | - | Coin, Start |
| `bbust2` | Trigger, Pump, Bomb, Pause | - | - | Coin, Start |
| `roadedge`, `xrally` | Accelerate, Brake, View 1, Pause | Shift Down, Shift Up | View 2, BGM 1, BGM 2 | Coin, Start |

Each title's names for them are in `ports/<set>/buttons.txt`, a line a button and `-` for one without use, as the Pinedra Collection reads them. The Collection, or
`standalone/hng64_setup.sh` without it, writes them into the title's `.mra`, and MiSTer's button dialog then shows them. `test_port inputs` checks the files
against the layouts.

## SDRAM

A 32 MB module, as today. Tile VRAM only; textures if step D of the plan is taken.
