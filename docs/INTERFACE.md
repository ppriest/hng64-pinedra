# The interface between the ARM and the core (draft)

Pinedra's control block, command ring, fences and input ring, as Gradius IV uses them (`gradius4-pinedra/docs/INTERFACE.md`). This file has only what
differs. Nothing here is built.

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

`NOP`, `FENCE`, `COPY` (0x80) and `WRITE` (0x81) as in Gradius IV. `READ` (0x82) is not implemented: nothing needs it. New:

| Opcode | Name | Words | Content |
|---|---|---|---|
| 0x83 | `LINE` | 2 | Frame count, scan line. Holds the ring until the video starts to render that line of that frame. Goes on at once if it has passed |
| 0x84 | `VBLANK` | 2 | A bit 0 = the game's clear bit (tcram 0x50 bit 16); frame count. Holds the ring until that vblank, then takes the sprite list's snapshot and, with bit 0, ends the 3D frame. Late: done at the next vblank, and the old picture stays |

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
| 8 | Set-up: region addresses and sizes, per-game flags (today `hng64_romcfg`) | - |

- Targets 0 to 4 are the present `hng64_vbus` port's selects, 6 the present `dl_*` port of `hng64_3d`. The target field has four bits; `arm_host.sv` uses three and is widened.
- The sprite clear registers (0x2000D800, 0x2000E400) are worked out on the ARM and sent as target 0 writes.
- **Order.** The ring keeps the game's write order. The sender gathers writes between two lines or uploads and sends each word once, with its last value.
  3D commands do not depend on the scan line, so they go before a `LINE` that is waiting to be sent.
- `LINE` is sent only before 2D writes made while the picture is on screen. A frame with none has no `LINE`.
- The queue of 32 uploads stays in the core. When it is full the ring waits, not the game.

## Control block

Pinedra's words as in Gradius IV, with this core's own tag at 0x10. The core's own words:

| Offset | Written by | Content |
|---|---|---|
| 0x8000 | core | [15:0] `VBLANK` commands done; [31:16] 3D frames ended; [47:32] 3D frames finished; [63:48] uploads finished |
| 0x8008 | core | [15:0] vblanks at which the 3D was late; [31:16] `LINE` commands that came late |

- The ARM may run while "3D frames ended" is at most one ahead of "finished", and else waits at the vblank.
- The two late counts are the measure of gates G3 and G4 on the board.
- The vblank count at 0x2008 is the video's own, 61.65 Hz.

## Inputs

Pads, keys and OSD options arrive through the input ring and 0x2010. The ARM feeds them to the I/O MCU's ports, and the MCU's program passes them to the
game as on the board. DIP switches become OSD options.

## SDRAM

A 32 MB module, as today. Tile VRAM only; textures if step D of the plan is taken.
