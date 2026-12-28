// SPDX-License-Identifier: GPL-3.0-or-later
// The Hyper NeoGeo 64 board round the VR4300, as in MAME's src/mame/snk/hng64*.cpp: memory map, interrupts, DMA, timers, clock chip.
// The programs of the V53A and the I/O MCU, and the video hardware, are behind callbacks.
#pragma once
#include "../mips/mips.h"

enum { MACH_LINES = 528, MACH_FIFO_CLOCKS_50M = 0x200 * 8 };
enum { IRQ_VBLANK = 1 << 0, IRQ_RASTER = 1 << 1, IRQ_FIFO = 1 << 3, IRQ_NETWORK = 1 << 11, IRQ_MCU = 1 << 17 };

// what the video hardware is sent; the numbers are the ring's targets (docs/INTERFACE.md)
typedef enum { VT_SPRITE, VT_SPRITE_REG, VT_VIDEO_REG, VT_PALETTE, VT_TCRAM, VT_TILE, VT_DLIST, VT_3D_CTRL, VT_NONE } vtarget_t;

typedef struct machine machine_t;
struct machine {
    mips_t   *cpu;

    // memories in the game's byte order; a video memory here is the copy that the game's reads come from
    uint8_t  sprite[0xc000], sprite_reg[0x14], tile[0x80000], video_reg[0x38], palette[0x4000], tcram[0x60];
    uint8_t  dlist[0x220], ctrl3d[0x30], fb3d[2][0x60000];
    uint8_t  nvram[0x4000], dpram[0x800], com[0x1008], sound_ram[0x200000], sysreg[0x1100];
    bool     nvram_dirty;

    uint32_t irq_pending, irq_level;
    uint32_t raster[2]; bool raster_half;
    uint32_t dma[3];                        // start, destination, length
    uint8_t  mcu_command, io_board;         // io_board: which I/O board the program expects, by set
    uint16_t to_sound[2], from_sound[2];    // the mailboxes
    uint8_t  rtc_reg[3];

    // time, in CPU clocks
    uint32_t clock;                         // of the CPU, Hz
    uint32_t line_at, line_len;             // in 1/256 clocks: when the next line starts, how long one is
    uint32_t line;                          // 0-527, the picture is 0-447
    uint32_t fifo_left;                     // until the 3D says it has taken the last upload; 0: nothing sent
    uint64_t com_left;                      // until the network counts as answered, with no other cabinet

    void *host;
    void (*video)(machine_t *, vtarget_t, uint32_t offset, uint32_t v, uint32_t mask);
    void (*vblank)(machine_t *, bool swap); // swap: the game wants a new 3D picture
    void (*sound_run)(machine_t *, bool on);
    void (*sound_irq)(machine_t *);         // a command is in to_sound
    void (*mcu_irq)(machine_t *);           // a command is in dpram[0]
    void (*wall_clock)(machine_t *, int t[7]);  // s, min, h, day, month, year of the century, day of the week (0 = Sunday)
};

void     machine_init(machine_t *m, mips_t *cpu, uint32_t clock);       // connects itself to the CPU
void     machine_reset(machine_t *m);
uint32_t machine_read(machine_t *m, uint32_t a, uint32_t mask);
void     machine_write(machine_t *m, uint32_t a, uint32_t v, uint32_t mask);
void     machine_irq(machine_t *m, uint32_t bits);
uint32_t machine_until_event(const machine_t *m);   // clocks until something happens by itself
void     machine_advance(machine_t *m, uint32_t clocks);                // at most that many
