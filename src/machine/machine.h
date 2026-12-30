// SPDX-License-Identifier: GPL-3.0-or-later
// The Hyper NeoGeo 64 board round the VR4300, as in MAME's src/mame/snk/hng64*.cpp: memory map, interrupts, DMA, timers, clock chip.
// The programs of the V53A and the I/O MCU, and the video hardware, are behind callbacks.
#pragma once
#include "../mips/mips.h"

enum { MACH_LINES = 528, MACH_FIFO_CLOCKS_50M = 0x200 * 8, MACH_FRAC = 16 };
enum { IRQ_VBLANK = 1 << 0, IRQ_RASTER = 1 << 1, IRQ_FIFO = 1 << 3, IRQ_NETWORK = 1 << 11, IRQ_MCU = 1 << 17 };

// what the video hardware is sent; the numbers are the ring's targets (docs/INTERFACE.md)
typedef enum { VT_SPRITE, VT_SPRITE_REG, VT_VIDEO_REG, VT_PALETTE, VT_TCRAM, VT_TILE, VT_DLIST, VT_3D_CTRL, VT_NONE } vtarget_t;

typedef struct machine machine_t;
struct machine {
    mips_t   *cpu;

    // memories in the game's byte order; a video memory here is the copy that the game's reads come from
    uint8_t  sprite[0xc000], sprite_reg[0x14], tile[0x80000], video_reg[0x38], palette[0x4000], tcram[0x60];
    uint8_t  dlist[0x220], ctrl3d[0x30], fb3d[2][0x60000];
    uint8_t  nvram[0x4000], dpram[0x800], com[0x1008], sysreg[0x1100];
    uint8_t  *sound_ram;                    // 2 MB, shared with the V53A
    bool     nvram_dirty, sound_on;

    uint32_t irq_pending, irq_level;
    uint32_t raster[2]; bool raster_half;
    uint32_t dma[3];                        // start, destination, length
    uint8_t  mcu_command, io_board;         // io_board: which I/O board the program expects, by set
    uint16_t to_sound[2], from_sound[2];    // the mailboxes
    uint8_t  rtc_reg[3];

    // Time, in CPU clocks since power-on; what ends in _f in 1/65536 of one. An event at t comes when the CPU has gone past t, and a picture line is named by when it starts
    uint32_t clock;                         // of the CPU, Hz
    uint64_t now;                           // at the start of the run
    uint64_t frame_f, line_f, vblank_f;     // how long they are; when the last vblank began
    uint32_t first_blank;                   // the vblank's first line: 448, 432 in fatfurwa
    bool     one_rate;                      // 61.65 Hz whatever the picture's size, as the core's raster has it
    uint64_t vblank_at_f, line_at_f; uint32_t line_at;      // the next ones: vblank, a line that matters
    uint64_t fifo_at, com_at, compare_at, count_zero;       // the 3D has taken the last upload; the network counts as answered, with no other cabinet; Count is Compare. 0: not set
    uint32_t vblanks, first_line, fifo_clocks, count_was;

    void *host;
    void (*video)(machine_t *, vtarget_t, uint32_t offset, uint32_t v, uint32_t mask);     // before the word is stored
    void (*resized)(machine_t *);           // after the picture's size was
    void (*vblank)(machine_t *, bool swap); // swap: the game wants a new 3D picture
    void (*sound_run)(machine_t *, bool on);
    void (*sound_irq)(machine_t *);         // a command is in to_sound
    void (*sound_wrote)(machine_t *);       // to its RAM while it runs
    void (*mcu_irq)(machine_t *);           // a command is in dpram[0]
    void (*mcu_read)(machine_t *);          // dpram is being read; may be 0
    void (*irq_line)(machine_t *, bool on); // instead of the CPU's, for checks
    void (*wall_clock)(machine_t *, int t[7]);  // s, min, h, day, month, year of the century, day of the week (0 = Sunday)
};

void     machine_init(machine_t *m, mips_t *cpu, uint32_t clock, uint8_t *sound_ram);   // connects itself to the CPU. sound_ram: 2 MB
void     machine_reset(machine_t *m);
uint32_t machine_read(machine_t *m, uint32_t a, uint32_t mask);
void     machine_write(machine_t *m, uint32_t a, uint32_t v, uint32_t mask);
void     machine_irq(machine_t *m, uint32_t bits);
uint64_t machine_time(const machine_t *m);          // now, also in a callback
uint32_t machine_line(const machine_t *m);          // the beam's
uint64_t machine_next(const machine_t *m);          // when something happens by itself: the CPU has to have got there
void     machine_ran(machine_t *m);                 // after a run of the CPU: the time it took, and what has come due
