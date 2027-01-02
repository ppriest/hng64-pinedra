# Hyper NeoGeo 64 on the MiSTer: the CPUs and sound on the ARM, the 3D in the FPGA

Status: **approved. Phases 0 and 1 pass their gates. Phase 3 is under way: all seven sets boot on the board.** Phase 2 is under way in the core's
repository. Results: [phase 0](#phase-0-results), [phase 1](#phase-1-results), [phase 3](#phase-3-results).

Tags: **[M]** measured for this plan (`tools/survey.py`, `tools/survey_report.py`, `tools/census.py`; MAME 0.289; all seven sets,
frames 1500-6000 from power-on, attract and scripted play), **[H]** from the Arcade-HyperNG64_MiSTer docs or its fit report
(`71c19f2`, seed 7), **[B]** measured on the DE10-nano by a sibling project, **[E]** estimate, not tested.

![What runs where](split.svg)

## Decision

1. **The ARM runs everything with a program in it**: the VR4300, the V53A sound CPU, the I/O MCU, the board logic round them, and the
   L7A1045 sound DSP.
2. **The FPGA keeps the 3D (display lists, T&L, rasteriser), the 2D and the video timing.** The 2D stays because it reads tile ROM and
   mixes with the 3D line by line.
3. **Emulate the VR4300 with a recompiler.** Hot functions go to C one at a time, only where a profile asks.
4. **Clocks: VR4300 100 MHz, V53A 16 MHz, I/O MCU 8 MHz, as on the board.** The present core runs the VR4300 at 75 MHz **[H]**.
5. **The hand-over is Pinedra's control block and command ring in DDR3**, as in Gradius IV, with two commands more. [INTERFACE.md](INTERFACE.md)
   is the draft.
6. **The CPU side is this project. The core stays in `Arcade-HyperNG64_MiSTer`, on a branch `pinedra`**; its `main` does not change.
7. **Stop at gate G1 or G2 if the ARM cannot hold the load**, before any FPGA work.

## Settled in the review

| Question | Decision |
|---|---|
| The L7A1045 sound DSP: ARM or FPGA? | ARM. It is sound hardware; the FPGA is the fallback |
| VR4300 clock: the board's 100 MHz or MAME's 50 MHz? | 100 MHz, always. `hng64 -c 50` is MAME's 50 MHz, for checks |
| A 3D frame that is late: hold the game or hold the picture? | The picture stays one frame longer. Only at two frames behind does the game wait |
| Own recompiler or a port of Mupen64Plus's? | Own; Mupen64Plus's is the fallback |

## Why it slows down today

- The 3D takes uploads into a queue of 32. When it is nearly full, the core holds back the game's interrupt 3, and "Game speed Auto" then hides
  a vblank from the game **[H]**.
- One of the captured frames needs more than a frame's 3D clocks, and two more are within 10% of it:

| Capture **[H]** | 3D clocks, of 1,622 K in a frame at 61.65 Hz | Limited by |
|---|---|---|
| `bbust2` 2000 | 1,760 K (109%) | geometry engine |
| `sams64` 2500, a 3D frame every second video frame; an earlier build | 3,180 K of 3,244 K (98%) | geometry engine |
| `fatfurwa` 2500 | 1,524 K (94%) | rasteriser and its memory |
| `roadedge` 4200 | 1,387 K (86%) | |
| `buriki` 2500 | 1,306 K (81%) | |

- The FPGA is 86% full **[H]**, and slow versions of some geometry instructions were taken to meet timing **[H]**.

Moving the CPU does not speed up the 3D by itself. It gives the room to do so, and phase 4 is where the slowdown goes.

## The CPU/FPGA interface

### What crosses

Per frame, range over the seven sets, play and attract **[M]**:

| Traffic | p95 | Worst |
|---|---|---|
| 2D: sprite list, tile VRAM, registers, palette, bytes | 1,053 to 11,488 | 570,864 (loading) |
| 3D: display lists and registers, bytes | 2,560 to 10,494 | 13,834 |
| Display-list uploads | 5 to 35 | 67 |
| Reads of 2D memory | 3 to 86 | 15,436 |
| Reads of 3D registers | 9 to 13,390 | 14,244 |
| CPU accesses to the 3D frame buffers | 0 | 0 |

- **No read has to go to the FPGA.** 2D memory is read back from the ARM's own copy. The 3D register the two Samurai Shodown games poll reads
  0 in MAME and in the core. The vblank flag comes from emulated time.
- The 3D frame buffers were not touched after frame 1500. Boot was not looked at.

### When it crosses

Lines of 528 after the vblank interrupt, play, right to about 3 lines **[M]**:

| Set | Uploads p50 / p95 / p99 | Video register writes |
|---|---|---|
| `sams64` | 65 / 184 / 196 | at the interrupt; 19% later, to line 424 |
| `sams64_2` | 60 / 151 / 206 | at the interrupt |
| `fatfurwa` | 6 / 14 / 14 | at the interrupt; 14% round line 414 (the floor's split) |
| `buriki`, `roadedge`, `xrally`, `bbust2` | 2-4 / 9-19 / 10-20 | at the interrupt |

- The 3D has its work early, so it has nearly the whole frame. In `sams64` and `sams64_2` half of the frames have uploads **[M]**.
- Some writes belong to a scan line. `sams64` also writes tile VRAM while the picture is on screen **[H]**.

### The hand-over

![One frame between the ARM and the FPGA](frame.svg)

- **The ARM runs ahead of the beam.** Emulated time inside a frame goes as fast as the ARM can. A write that belongs to a scan line is sent
  after a `LINE` command, and the core holds the ring until the beam is there. If the beam has passed, the write is done at once.
- **`VBLANK` ends a frame in the ring.** It takes the sprite list's snapshot and, if the game has the clear bit set, ends the 3D frame. Today
  the core's own vblank does this, and a late upload is then shown part drawn **[H]**. As a ring command it cannot come between the uploads.
- **When the 3D is late**, the last finished picture stays on for another frame. The ARM may be one 3D frame ahead; at two it waits at the
  vblank, and the game slows as with today's "Auto". Phase 4 is to make this rare enough not to be seen.
- Interrupt 3 is raised in emulated time, as MAME does, and is no longer held.
- **One frame of delay is added, 16 ms**, which the plan first ruled out: the games' work in the vblank takes longer on the ARM than the vblank lasts, and the top of the picture was drawn
  before it arrived ([INTERFACE.md](INTERFACE.md)). The 3D is shown one frame behind the 2D, as before **[H]**.

### Cost

At p95 the two streams are under 22 KB a frame: 0.03 ms of write-combined copying at 658 MB/s **[B]**. The worst loading frame, 571 KB, is 0.9 ms
at that rate and 2.1 ms at the 270 MB/s VF4 FT measured for a copy.
The ring's tail is seen 9-12 us after it is stored **[B]**.

## Running the VR4300

### Load

Busy, of MAME's 50 MHz at one instruction a clock; MAME models no cache or bus waits **[M]**:

| Set | Attract p50 / p95 / p99 | Play p50 / p95 / p99 | p95, instructions a frame |
|---|---|---|---|
| `sams64` | 1 / 33 / 36% | 1 / 44 / 50% | **354 K** |
| `sams64_2` | 1 / 28 / 42% | 1 / 38 / 46% | 312 K |
| `fatfurwa` | 11 / 25 / 28% | 20 / 23 / 25% | 203 K |
| `buriki` | 5 / 13 / 14% | 19 / 20 / 21% | 164 K |
| `roadedge` | 12 / 19 / 29% | 5 / 29 / 30% | 234 K |
| `xrally` | 13 / 18 / 80% | 5 / 24 / 27% | 195 K |
| `bbust2` | 3 / 39 / 100% | 13 / 39 / 92% | 320 K |

- Gradius IV's recompiler does 41-105 M instructions/s on the board **[B]**. At that rate 354 K instructions take 3.4 to 8.6 ms of the 16.2 ms
  frame **[E]**. That code has no floating point and is 32-bit, so gate G1 measures it again.
- Frames at 100% come alone or in short runs, the longest 16 (`xrally`). They look like loading; not traced.
- **The same work at 100 MHz is the same number of instructions**, so the clock does not raise the ARM's load in normal frames. It raises the
  ceiling in full frames, which the ARM may not reach: a load can take longer than on the board.

### The code

From samples of the busy code in play.

| | Result **[M]** |
|---|---|
| Changes at run time | None of the 68-106 sampled code pages a set differs between frames 3000 and 6000 |
| Floating point | 24% of busy instructions in `sams64` and `sams64_2`, 31% in `buriki`, 0-5% elsewhere. Single precision in the Samurai Shodowns; a fifth of it double in `buriki`, more in `roadedge` and `bbust2` |
| 64-bit | Loads and stores 8.5% in the two Samurai Shodowns, 0.2% elsewhere. Arithmetic 0-0.7% |
| Concentration | The top 10 functions make 46% (`buriki`) to 74% (`fatfurwa`, `bbust2`) of the busy time |
| Waiting | Each game has one or two short wait loops. `fatfurwa` draws random numbers in its loop |

### Options

| | Effort | Main risk |
|---|---|---|
| Interpreter | Small | Too slow for the p95 frames **[E]**. Needed anyway as the reference |
| MAME's recompiler | - | No 32-bit ARM back end |
| **Own recompiler, on Gradius IV's ARM emitter and test method** | Medium | Correctness, covered by comparison with MAME |
| Mupen64Plus's `new_dynarec` | Medium | Has an ARMv7 back end for this CPU. Tied to the N64's memory map; per-file licences not checked. The fallback |
| Decompile all seven programs | Very large | Behaviour errors, a set at a time |

What the recompiler needs beyond Gradius's: single and double floating point on the ARM's VFP; 64-bit registers, kept as 32-bit where the
upper half is only the sign; the TLB as a fixed table, with a slow path when it is rewritten; translated code dropped on `CACHE` and DMA.

- **Wait loops become sleeps** up to the next interrupt. `fatfurwa`'s random numbers are still drawn, in C, or the fights would not vary as they do.
- **Clock model:** 100 MHz, one clock an instruction, with the manual's extra clocks for multiply, divide and floating point. No cache or bus
  waits, so heavy frames finish a little sooner than on the board. A switch gives MAME's 50 MHz, for comparison.
- **Native C for hot functions** comes last, by address, each checked against the recompiler. It is needed only if G1 is close.

## Sound and the I/O MCU

- MAME's V53A and L7A1045 already run on the ARM in the sound server: 57-66% of a CPU in `buriki`, 79-90% or more in `sams64`, 90-95% in races
  with gaps. The V53A core is about 80% of the time and the L7A1045 13% **[B]**.
- Plan: a fast V53A core with direct memory access, at 16 MHz as decided for the sound server; the L7A1045 in NEON; both in this program, with the mailbox in memory
  and output to `/dev/MrAudio`. The same steps took Gradius IV's 68000 sound board from 56.7% to 9.7% of CPU 1 **[B]**. Target: gate G2.
- **The L7A1045 is taken as sound hardware, so on the ARM.** If G2 fails, its mixer can go into the FPGA's free space instead.
- The I/O MCU's program runs in an interpreter, on CPU 0 with the VR4300: the game waits for its answers. Each instruction in ROM is decoded once (`src/io/tlcs870/tlcs870_fast.cpp`).

## What the FPGA loses, and what the space buys

| Goes **[H]** | ALMs | M10K | DSP |
|---|---|---|---|
| VR4300 | 8,431 | 26 | 9 |
| I/O MCU | 1,336 | 25 | 0 |
| Main board I/O | 693 | 32 | 0 |
| Sound bridge | 274 | 3 | 0 |
| Bus, DMA, clock crossing, main memory and ROM paths | 757 | 4 | 0 |
| **Sum** | **11,490** | **90** | **9** |
| Ring reader and input ring, as in the Hornet core | -644 | -1 | 0 |

| Core | ALMs of 41,910 | M10K of 553 | DSP of 112 |
|---|---|---|---|
| Today **[H]** | 36,244 (86%) | 466 (84%) | 71 (63%) |
| After the cut **[E]** | about 25,400 (61%) | 377 (68%) | 62 (55%) |

The CPU's PLL goes too, and so does nearly all SDRAM traffic: tile VRAM is what stays there.

### Where the space goes

One change at a time, each measured in `g3d_tb` before it is built. Baseline: the table above.

| Step | What | Expected |
|---|---|---|
| A | **Geometry engine: the slow instructions (LDX, DIV, ADA, LOG2, NORM) made one clock or run beside the others** | The core's model takes `sams64` 2500 from 3,180 K to 2,770 K, or 2,220 K with every one in one clock **[H]**. If `bbust2` 2000 gains in the same ratio, it goes from 1,760 K to 1,530 K or 1,230 K **[E]** |
| B | **Rasteriser: span walker, two pixels a clock where a span allows** | `fatfurwa` 2500 took 944 K clocks for 439 K pixels with no memory waits, before the walker's last change **[H]** |
| C | **Memory: larger depth cache (1 KB now) and texture cache (8 KB now)** | Memory waits added 359 K clocks to that frame **[H]** |
| D | Textures in the freed SDRAM, so that depth and colour have DDR3 to themselves | Not known: that frame's 50 K texture lines would take over half of the SDRAM's time **[E]** |
| E | 3D clock above 100 MHz, if the emptier FPGA allows it | A few percent **[E]** |
| F | A second geometry engine: 3,081 ALMs, 24 M10K, 3 DSP | Only if A falls short. Uploads depend on state left by earlier ones, so the ARM would have to send each with its full state |

A comes first: it is what holds the only captured frame over its budget. The present captures are few, and the MAME data behind them is no longer on
disk, so phase 2 records them again, with heavy frames from play added.

## Phases and gates

| Phase | Work | Gate |
|---|---|---|
| 0a | VR4300 interpreter; board logic | Every register equal to MAME's, instruction by instruction, in windows of all seven sets |
| 0b | Recompiler | Equal to the interpreter on those windows and on random code. **G1, on the board: p95 work of 8 ms or less in the heaviest windows, CPU 0 alone** |
| 0c | Fast V53A, NEON L7A1045 | Same chip writes as MAME's core. **G2, on the board: 20% of CPU 1 or less in the heaviest music.** Sound is to be as small as it can be: CPU 1 is needed for more |
| 1 | The whole CPU side in one program, on PC and ARM, into a model of the core. The Pinedra start animation, into the model | Every 2D, 3D and sound write in MAME's order, all seven sets, boot to play |
| 2 | Core, branch `pinedra`: CPU side out, ring in. Captures recorded again | The benches' pictures equal today's; timing met; the area as estimated |
| 3 | Joined on the board: pads, DIPs, NVRAM, sound, overlay, start animation | All seven sets boot and play. The animation plays once a core load, and not with `PND_SPLASH=0`. **G3: vblank to fence 1 ms or less at p99.9** |
| 4 | 3D speed, steps A to F | **G4: every capture under 1,460 K clocks (90% of a frame), and no late 3D frame in a scripted run of each set** |
| 5 | Pinedra Collection package, loading from the player's MAME zips | Starts from and quits to the Collection |

Phases 0a to 1 need no FPGA build. The core is not touched before phase 2.

**On the branch, phase 2 removes** `rtl/cpu/`, `rtl/io/`, `hng64_bus.sv`, `hng64_io.sv`, `hng64_sndbridge.sv`, `hng64_keyboard.sv`, `hng64_dma.sv`,
`hng64_mainmem.sv`, `hng64_romload.sv`, `hng64_romcfg.sv`, `pll_cpu.v` and the debug probes for them. **It keeps** `rtl/3d/`, `hng64_3d.sv`,
`hng64_3d_bridge.sv`, `rtl/video/`, `hng64_ddram.sv` and the SDRAM controller. `arm_host.sv` comes from the Hornet core.

**Start animation:** the Pinedra logo, before the game's first frame, as in Gradius IV's `src/splash/`: the SDK's `splash.c` unchanged, drawn by the CPU,
sent to this core's tile layer. `PND_SPLASH=0` never plays it, `1` always does. Otherwise it plays at the first start after a core load, unless
`splash=0` is in `/media/fat/pinedra/settings/all.cfg`. A button skips it.

**Reused from Gradius IV:** `src/splash/`, `src/host/link.c` (ring sender), `src/port/` (main loop, input ring, overlay), `src/sound/` (sound thread, resampler), the ARM
emitter in `src/ppc/dynarec.c`, and the isolated-CPU start scripts.

## Phase 0 results

### 0a: interpreter and board logic

| Check | Result |
|---|---|
| Interpreter (`src/mips/interp.c`) against MAME's trace, all registers before every instruction, RAM, COP0 and the TLB at the end (`tools/windows.py`) | 31 windows of the seven sets match: reset, start-up DMA, attract, play, loading. 45.3 M instructions, 3.46 M device accesses in MAME's order |
| Board (`src/machine/machine.c`) behind it (`bench/windows.sh`) | 559,389 reads have MAME's value; 10,841 are the first of a memory the window did not start with, and are taken from MAME; 8,346 belong to other chips and are fed |

- Fed, so not checked: interrupt times, Count, the clock chip, the I/O MCU's and network's memory, the sound CPU's answers. They are phase 1's.
- Not executed in any window, so not checked against MAME (0b's random code compares only the recompiler with the interpreter): LWL, LWR, SWL, SWR, LL, SC, DMULT, DDIV, the traps, CEIL, FLOOR and ROUND.
- MAME's oddities that are followed: [MAME_KLUDGES.md](MAME_KLUDGES.md).

For the recompiler, from the same windows (`bench/mix.c`):

- All code and all RAM data are reached through kseg0; devices through the TLB at 0xC0000000 and up. Status.FR is clear only in part of `fatfurwa`'s interrupt handler.
- Registers hold real 64-bit values only in `sams64` and `sams64_2`, mostly in copy loops with LDL/LDR/SDL/SDR.

### 0b: recompiler

`src/mips/dynarec.c`, MIPS to ARMv7 with VFP. Checked under qemu-arm, which says nothing about speed.

| Check | Result |
|---|---|
| The 31 windows, whole and in chunks of 997 instructions (`bench/windows_arm.sh`) | 62 of 62 runs equal the interpreter's, and MAME's state at the end |
| Random code with loops, calls, code rewritten between runs, interrupts, ERET, tile memory and skipped waits, 12 seeds of 40,000 cases (`bench/fuzz.sh`) | Equal to the interpreter |

- The frame wait of `sams64` and `sams64_2` copies a pad record and reads the 3D status every round. One full period is interpreted; if it comes back
  to the same registers, counters apart, and wrote nothing that it read, the rest is skipped (`idle_rounds`, addresses in `src/machine/games.h`).
  Instructions run in `sams64-play`: 412 K a frame before, 209 K after. The round is kept for the next slices, with its state at each pass, and is not interpreted again
  while the registers, the memory, the code and the devices that it reads are as they were (`idle_again`; `IDLECHECK=1` with `bench/free_run` runs each such round and compares).
- Simple wait loops are skipped to the next event. `fatfurwa`'s draws random numbers and is run, 55% of its instructions in the play window.
- The interpreter still does what is rare: 0.4% of the instructions or less in any whole window.
- Returns to C cost about 1,000 clocks each. Going between 32-bit and 64-bit blocks, `DMULT`, FP conversions from 64-bit integers, writes to Status and
  `ERET` are therefore in generated code. The table for jumps to a register looks in two slots, and there is one for each setting of Status.FR.
  `sams64_2-play` returns to C 92 times in its two frames.
- **RAM, ROM and tile memory are held as 32-bit words in the ARM's order**, so words need no byte swap and FP loads go straight to the FPU. The byte of
  MIPS address `a` is at `a ^ 3`. Anything loaded into them, or read from them byte by byte, has to allow for that.
- A block goes on through a jump or call whose target no other block has, through calls of short functions, and through returns from both.
- A block that jumps back to its own start keeps its registers in place. Such loops are 47% of the instructions in `buriki-play` and `bbust2-play`.
- **Tile memory is the ARM's own copy, written by the generated code**, with a mark for every 64 bytes. The marked blocks go to the ring before the next
  thing they have to come before. `buriki-play` writes all 512 KB of it, 131,072 words. The timing program does the same into a buffer.
- `bench/pack.sh` makes the G1 package, `build/board/hng64-bench/`: 15 windows, timed on CPU 0 and on CPU 1. `PROF=1` makes `time_dyn` sample where
  the time goes, for `bench/prof.py`.

**G1: passed in all 15 windows.** Milliseconds, menu core loaded, 800 MHz, CPU 0 at real-time priority, caches emptied before each pass. Gate: 8 for
the p95 of the heavier frame **[M]**. A window is two vblank frames. In the fighting games' the first has nearly all the work, so the mean over the
window hides the frame that counts.

| Window | Heavier frame, median (p95 of the repeats) | Other frame |
|---|---|---|
| `sams64_2-play` | 7.1 (7.3, 7.5 and 7.8 in three runs) | 0.1 |
| `bbust2-load` | 6.3 (6.6) | 4.3 |
| `xrally-load` | 5.7 (5.9) | 3.7 |
| `sams64-load` | 5.0 (5.3) | 4.1 |
| `roadedge-play` | 4.7 (4.8) | 3.0 |
| `sams64_2-attract` | 4.5 (4.6) | 0.3 |
| `buriki-attract` | 4.4 (4.5) | 1.3 |
| `sams64-play` | 4.0 (4.1) | 0.1 |
| `buriki-play` | 3.9 (4.1) | 3.3 |
| `sams64-attract` | 3.8 (3.9) | 0.1 |
| `roadedge-attract` | 3.8 (3.9) | 1.7 |
| `xrally-play` | 3.5 (3.8) | 2.1 |
| `bbust2-play` | 3.4 (3.5) | 3.1 |
| `fatfurwa-play` | 2.7 (2.9) | 2.5 |
| `bbust2-attract` | 2.6 (2.8) | 2.2 |

- Single passes were slower than the p95 in most windows, up to 31 ms for a pass's mean. Why is not known.
- **New code is slow the first time: 19-110 ms a frame with its translation, 109 in `sams64_2-play`.** What that does to a scene change in play is not
  measured.
- `sams64_2-play` misses the first instruction cache 71 K times a frame, which stalls it for 18% of its clocks. No block is more than a few percent.
- In `sams64_2-play` 1,074 instructions are interpreted because an interrupt falls inside a block, and the windows need it at the exact instruction.
  Phase 1 can let the block finish.
- Most stores that still go through C there are copies to the display list and to sprite RAM. Phase 1 can hold both as marked memory, like the tiles.

### 0c: sound

The port in the sound server (`src/sound/PROVENANCE.md`) with a second CPU loop (`nec_fast.inc`) and a second mixer (`l7a1045.cpp`). MAME's own stay in,
as the reference, behind a switch. The CPU loop uses MAME's instruction bodies, taken from its source by `gen_fast.py`.

| Check, fast against MAME's code | Result |
|---|---|
| Seven captured runs of 86-90 s from the main CPU's side (`tools/sound.py`), at 16 MHz (`bench/sound.cpp`) | Every I/O access with its clock (23.6 M), CPU state and sound RAM every 10 ms, every sample: equal, on the PC and on ARM |
| Random V33 code with interrupts and I/O (`bench/fuzz_v33.cpp`) | 660,000 cases equal on the PC, 18,000 on ARM: registers, flags, clocks, prefetch, memory |
| Random L7A1045 registers and DMA, sound-RAM voices among them (`bench/fuzz_dsp.cpp`) | 4,500 cases on the PC, 9,000 on ARM, 78 M samples: equal |

- The reference is the port, not MAME running beside it.
- Voices are mixed a stretch at a time instead of between any two register accesses, up to eight side by side in NEON (`l7a1045_neon.inc`). A voice alone,
  and the PC, use plain C.
- The sound programs read every voice's envelope and set its next target all the time. That no longer splits a stretch: envelopes and positions are worked
  out without the samples, and changes of envelope, filter and pitch wait with their time (`m_later`) until the mixer gets there.
- NEON picks eight samples at a time out of the sample ROM by a table look-up, for pitches under two bytes a sample.
- On the PC, in C, the two take 1.1-1.3% of a CPU, MAME's code 3.2-3.5% (`sams64`, `buriki`).
- The CPU's state never repeats between two interrupts (about 1,900 a second) in the first 15 s of all seven captures, so there is no idle time to skip.
  It runs 2.4-2.7 M instructions a second. That took 75% of the sound's time, so there is a V33 recompiler.
- `bench/pack_sound.sh` makes the package, `build/board/hng64-sound-bench/`: all seven captures on CPU 1 at nice -10, flat out and 10 s at real speed.

**G2: passed in all seven sets, with the sound CPU run 4 ms at a time.** Percent of CPU 1, 800 MHz, nice -10, beside Main and the menu core. Gate: 20 for
the heaviest 10 s at real speed **[M]**.

| Capture | Heaviest 10 s at real speed | Whole capture flat out, mean | Its p95 second |
|---|---|---|---|
| `bbust2` | 19.5 (19.2 in a second run) | 17.1 | 19.0 |
| `fatfurwa` | 18.8 | 15.4 | 18.4 |
| `roadedge` | 18.1 | 14.1 | 17.6 |
| `sams64` | 18.1 | 13.7 | 17.0 |
| `buriki` | 17.4 | 15.9 | 17.7 |
| `xrally` | 16.8 | 14.3 | 16.0 |
| `sams64_2` | 14.9 | 12.5 | 14.5 |

- The step matters. `bbust2` takes 22.8 in steps of 1 ms, 19.5 of 4 ms and 19.1 of 10 ms. So the sound thread has to run 4 ms or more behind, and phase 1
  has to show that the main CPU can wait that long for the sound CPU's answers.
- One second of each capture takes 18-52% flat out. In the paced runs of `buriki` and `sams64` one step ended 8 ms late. Output has to be buffered for that.
- With MAME's instruction loop in place of the recompiler, and in steps of 1 ms, it was 42.8-50.2.

**The V33 recompiler** (`src/sound/nec_dyn.inc`, ARM only) takes its place.

- Blocks are known by PS, ip and the prefetch count, so their clocks are known when they are translated. A word at an odd address takes the only other
  path, in cold code.
- The 1 MB the V33 sees is one piece of host memory, its 16 pages mapped again at a bank write. A load or store is then one instruction.
- The end of a slice, interrupts and rare instructions stay with MAME's functions: 4,100 instructions a second of 2.7 M in the first 12 s of `buriki`.
- Every translation is dropped when code is written over or a bank changes (25 times in those 12 s, all told). The main CPU's writes to sound RAM have to call
  `sound_board::ram_changed`, in phase 1.

| Check, recompiler against MAME's code, under qemu-arm | Result |
|---|---|
| The seven captures whole (`bench/check_sound.sh`) | Equal: 23.5 M I/O accesses with their clocks, CPU state and sound RAM every 10 ms, every sample |
| Random V33 code with interrupts, I/O, bank changes and writes to code (`bench/fuzz_dyn.cpp`) | 132,000 cases equal on 18 seeds, 23 M instructions: registers, flags, clocks, prefetch, memory |

Left out of the random check: REP, HLT, flags loaded with the trap bit, undefined opcodes, and memory operands that are registers. MAME's function does those.

## Phase 1 results

One program has the VR4300, its board, the I/O MCU and the sound board in one order of time (`src/machine/system.c`), and sends the video through the ring
(`src/host/`) into a model of the core (`bench/core_model.c`).

| Check | Result |
|---|---|
| **The gate**: all seven sets beside MAME from power-on, 5,400 frames each, start-up, attract and scripted play (`tools/ref.py`, `bench/check_run.sh`) | Every device write and read of the VR4300 in MAME's order, the writes with MAME's value: 77 M writes, 89 M reads; 294,297 interrupts at MAME's instructions. PC with the interpreter, ARM build with the recompiler under qemu |
| The ring, in the same runs | The model has what the game's writes give one by one: the 2D at every picture line, the 3D's memory at each of 182,407 uploads, the sprite list and the 3D's registers at every vblank |
| By itself, only the inputs from MAME (`bench/free_run.sh`): 5,400 frames at 100 MHz, 2,600 at 50 | All seven sets boot and play. The model's tile memory equals the game's at every vblank |
| Phase 0's checks on the changed code | 31 of 31 windows with the interpreter, 62 of 62 runs with the recompiler; 800,000 random cases of the VR4300's recompiler and 160,000 of the V33's |
| I/O MCU against MAME's trace (`bench/check_mcu.cpp`) | All seven sets, 2,400 frames |
| I/O MCU's fast interpreter against MAME's code (`bench/check_mcu_fast.cpp`) | Every address of the ROM on random states, 29 million cases |
| Speed of `sams64_2` on the board, the ARM at 800 MHz, 73 s of attract mode and 93 s of play (`bench/perf_on_board.py`, `bench/perf_report.py`) | 99.5% and 99.8% of the arcade's; 89.4% and 87.5% with 0.2.0. `bench/time_port`, a recorded fight: 6.0 ms a frame, 14.9 before |
| Start animation (`bench/test_splash.c`) | 71 pictures from the core's memories, tiles and registers are the ones drawn. 7.0 s, a picture a vblank; not with `PND_SPLASH=0`. The corner names the core, its clock and the runtime (`src/port/version.h`) |

- **Taken from MAME in the gate's runs, and counted**: the instruction at which an interrupt is taken (MAME's come up to 12 clocks earlier than here), the clock at each
  interrupt (1 off at most, 48 in `sams64` and `sams64_2`), the clock chip's time, and `buriki`'s 3,311 reads of Count, its random seed (1 off at most).
- The sound CPU's answers in the mailbox are MAME's in 7,708 of 7,762 reads, with the V53A at MAME's 32 MHz; the other 54 are `xrally`'s, from frame 5,057, and are
  taken from MAME. The port has the V53A at 16 MHz, where many answers come later.
- **The main CPU can run 4 ms ahead of the sound CPU**: in steps of 30 us, 1 ms and 4 ms the sets make the same uploads, and sound commands that differ by a few.
- At 100 MHz `sams64` and `sams64_2` make fewer uploads than at 50. In their first 2,700 frames the pictures were as many, and the packets 2% fewer and 31% more: the lists
  are fuller.
- `bbust2` could boot with dead inputs at 100 MHz. [MAME_KLUDGES.md](MAME_KLUDGES.md) has the cause and the change.

Not done here: the display list and sprite RAM as marked memory.

## Phase 3 results

The program is `src/port/`, the core the branch's `84e5f17`, the ARM at 800 MHz with CPU 0 to the game alone (`bench/tour_on_board.sh`).

| Gate | Result |
|---|---|
| All seven sets boot and play | All boot and show their 2D and 3D. Coin and start by keyboard work in all; a match or race was reached in `fatfurwa`, `bbust2`, `roadedge`, `sams64`, `buriki`, not yet in `sams64_2` and `xrally`. Pads: coin, start, A and Pause in `fatfurwa`, by a virtual pad through MiSTer's mapping (`bench/pad_on_board.py`) |
| Start animation | Once a core load, not with `PND_SPLASH=0` |
| TV game mode | Right against a simulated HDMI transmitter; on the board nothing is sent to a screen without ALLM. **Not tried with a TV that has it.** Off with `PND_TV_GAME=0` or Pinedra Collection's setting |
| **G3**: vblank to fence, p99.9 | 0.17-0.24 ms with the ring in step, before the change below. Since then a fence behind a picture waits for its vblank on purpose, so the port measures the core's answer to its `VBLANK`: 0.22-0.24 ms at p99.9 in `fatfurwa`. The other sets have not been measured since |

Time of a frame on CPU 0, 40 to 80 s from the load, start-up included, before the change below:

| Set | p50 | p95 | p99 | Longest | Sound, of CPU 1 | Vblanks with the 3D late |
|---|---|---|---|---|---|---|
| `bbust2` | 7.17 ms | 11.61 | 21.82 | 113 | 23.4% | 16 |
| `buriki` | 7.98 | 10.03 | 29.06 | 213 | 21.9% | 0 |
| `fatfurwa` | 10.66 | 12.23 | 21.76 | 111 | 21.9% | 1 |
| `roadedge` | 7.14 | 10.65 | 30.30 | 120 | 17.8% | 0 |
| `sams64` | 6.28 | 15.43 | 21.37 | 121 | 17.4% | 0 |
| `sams64_2` | 6.25 | 16.33 | 23.70 | 182 | 17.5% | 0 |
| `xrally` | 6.91 | 8.61 | 29.77 | 98 | 20.7% | 0 |

- **A picture is shown one vblank after the game's frame, whole**, in the Samurai Shodowns two ([INTERFACE.md](INTERFACE.md)). It costs 16 ms, there 32, between a button and the picture.
- **A picture shown again gets its splits again.** Before, Pause and every frame that took too long showed `fatfurwa`'s lower layers over the whole picture. On the board two shots of a pause
  2 s apart are equal, and the background is right. After its start-up 1 of 2,328 frames of `fatfurwa` took longer than a vblank.
- **`fatfurwa`'s screens before a match**: lines of an older picture, because a layer on its side took the core longer than a line. Gone with the core's `919ece3`: 0 lines not drawn in
  4,392 pictures (41 to 63 in a picture before).
- **Lines not drawn, attract mode**: 0 in `roadedge`, `buriki` and `fatfurwa` with the core's `8183158`, 48 s each at 15 kHz, and in `roadedge` and `fatfurwa` at 31 kHz. `roadedge`'s canyon scenes
  after "SNK PRESENTS" had 114,376 with `919ece3` and 10,128 with `3440bae`. The other sets had 0 with `919ece3` and have not run on `8183158`.
- **15 kHz on HDMI**: MiSTer's scaler wove the two fields, so what moved had teeth. The user chose its bob mode for 15 kHz; `8183158` sets it, 31 kHz stays progressive and has no teeth. **Bob has not
  been seen on a screen**: a screenshot is the scaler's memory, where the fields are still woven, and cannot show it. On a 15 kHz screen the picture has not been looked at either.
- **The Samurai Shodowns lose vblanks in their attract mode**: `sams64_2` 284 and `sams64` 110 in 2,000 frames, so they run about 12% and 5% slow. A frame takes 15.4 and 14.8 ms of 16.2 on
  average there, long and short ones in turn. `sams64_2`'s sound was as long before this change (6,352 steps in 2,745 frames, 6,382 since), so the loss is older. `fatfurwa` loses none.
- Pictures that came too late to be shown, 48 s with the start: `sams64` 103 and `sams64_2` 298 of 2,928, `fatfurwa` 48.
- `bbust2` crashed in two of five runs: an event of the sound board ran past the end of its 8 ms step, and the mixer then added samples in front of its
  buffer. Fixed in `snd_run` (`src/sound/port.cpp`); five of five runs without it since.

- **All seven sets on the core's `c8d05a1`** (seed 5), 45 s each at 15 kHz: 0 lines not drawn, 3 begun late in `roadedge` and none elsewhere, 0 vblanks with the 3D late.
- **The core on Pinedra's framework, `11061e2`** (seed 1; every clock met but the SDRAM reads, -1.918 ns, HDMI by 0.002 ns). All seven sets, 45 s each (`fatfurwa` 35 s and 300 s): 0 lines not drawn,
  9 begun late in `roadedge` and none elsewhere, 0 vblanks with the 3D late, 0 lines of HDMI's picture not written. The Samurai Shodowns run as on `c8d05a1`, runs in turn: vblanks missed `sams64` 211 and 213
  against 199 and 214, `sams64_2` 457 and 468 against 443 and 452, of 2,745 frames.
- **OSD lines, overlay and Service Mode on that core**: Beast Busters' lines chosen by keys arrive in the option word at the bits `PND_OSD_MAP` names, "Service Mode" opens the game's test menu, F9 takes the overlay away.
  How the OSD, HDMI and the analog output look on a screen has not been judged. A virtual pad played `fatfurwa` into a fight.
- **MiSTer's own screenshot is noise on this framework** (its section 21). `bench/shot_on_board.py` reads the core's HDMI buffer. A copy that takes longer than two vblanks, as it does while a game runs, can be cut.
- `fatfurwa` on `c8d05a1` for 1,758,665 frames in one run: 142 vblanks missed, 0 with the 3D late, 1,115 lines begun late, 51 not drawn, ended by a signal with 0.
- **Beast Busters' guns** on the board, by a virtual pad and mouse through MiSTer: the sight goes where the stick points (tilts of 40 and 80 of 127, both ways), stays when it is let go,
  and follows the mouse. The game uses the whole range, 0x80 the middle. This pad's D-pad did not get through MiSTer's mapping, and players 2 and 3 are tested on the PC only. No light gun has been tried.

Open: frames of 100 ms and more at start-up; about 25 dry sound steps at the start of `bbust2` and `fatfurwa`.

## Using both CPUs and the memory

From VF4 FT's record, `E:\Pinedra\vf4ft-sound\docs\performance.md`, measured on the board there. Not repeated here.

| There | Here |
|---|---|
| A write to `/dev/MrAudio` costs 55 us a call and 36 us a KB at 800 MHz. It writes 23 ms at a time | One write every frame or more, not one a mixer block: 3.2 KB a frame is 0.17 ms, 1% of CPU 1 **[E]** |
| A real-time thread with no idle time was stopped for 50 ms in a second by Linux's limit, and the sound with it | The game thread sleeps at every vblank. In full frames, as when loading, it must still leave idle time |
| Looking for 40 us before sleeping made 85% of the waits for the other thread free of system calls. A fifth of the game's thread had been `clock_gettime` | The ring's waits do the same, and read no clock while they look |
| Prefetching 256 bytes ahead reads memory at 892 MB/s instead of 552; prefetching lists in the model tables gave nothing | Prefetch for the tile memory's copy and the ring, not in the generated code |
| Log lines written to the card by the game's thread made frames of 75-200 ms | Logs go through a thread of ordinary priority |
| Two threads for one job cost 4 ms more a frame than one | CPU 1 gets whole jobs, such as the display lists' preparation, not halves of the CPU's |
| Runs at 1000 MHz | **G1 and G2 are measured at 800 MHz.** 1000 is an overclock that not every board takes (SDK, `06-environment.md`): the player's choice, not something the port may need |

## Risks

| Risk | What covers it |
|---|---|
| The recompiler misses G1 on floating-point code | Measured first; native C for the top functions; then `new_dynarec` |
| VFP results differ from the VR4300's (denormals, rounding modes, conversions) | Compared with MAME by register; slow path where they differ |
| The V53A core misses G2 | L7A1045 mixer in the FPGA |
| 100 MHz changes behaviour MAME's 50 MHz hides | `hng64 -c 50`; compare in play |
| Uploads late because Linux wakes the game late | CPU 0 as an isolated partition: vblank to fence 0.52 ms p99.9 under load, 2-11 ms without it **[B]** |
| Step A does not close timing at 100 MHz | The slow versions were timing fixes in a full FPGA; fall back to running them beside the others, then F |
| SpinalVoodoo's licence (triangle setup, span walker) is CERN-OHL-W-2.0, beside GPL 3 code in the core | Settled: its author says the combination is fine |

## Not measured

- On the board: the I/O MCU's share of CPU 0.
- What `xrally`'s and `bbust2`'s full frames do.
- Boot: the survey starts at frame 1500.
- How often play is as heavy as the captured 3D frames, and what the real board does when its 3D is late.
- Sets were played by scripted buttons, so later stages were not reached.
