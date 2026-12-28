// SPDX-License-Identifier: GPL-3.0-or-later
// NEC VR4300, big-endian, as MAME's recompiler models it (src/devices/cpu/mips/mips3drc.cpp): no caches, no overflow or address
// error exceptions, FP exceptions only for a division by zero.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MIPS_RAM_SIZE   0x1000000u
#define MIPS_PRG_SIZE   0x2000000u      // the cartridge at 0x04000000
#define MIPS_BIOS_SIZE  0x80000u        // at 0x1fc00000

enum { CP0_INDEX, CP0_RANDOM, CP0_ENTRYLO0, CP0_ENTRYLO1, CP0_CONTEXT, CP0_PAGEMASK, CP0_WIRED, CP0_BADVADDR = 8, CP0_COUNT, CP0_ENTRYHI,
       CP0_COMPARE, CP0_STATUS, CP0_CAUSE, CP0_EPC, CP0_PRID, CP0_CONFIG, CP0_LLADDR, CP0_ERROREPC = 30 };
enum { SR_IE = 1, SR_EXL = 2, SR_ERL = 4, SR_BEV = 0x400000, SR_FR = 0x4000000, SR_CU1 = 0x20000000 };
enum { CAUSE_IP2 = 0x400, CAUSE_IP7 = 0x8000 };         // the board's one interrupt line; Count reaching Compare
enum { TLB_ENTRIES = 32, PAGE_READ = 1, PAGE_WRITE = 2, PAGE_FIXED = 4 };

enum { SHADOW_BASE = 0x20100000, SHADOW_SIZE = 0x80000, SHADOW_ALL = SHADOW_SIZE + SHADOW_SIZE / 64 };

typedef struct { uint32_t mask, hi, lo[2]; } tlb_t;
typedef struct mips mips_t;

struct mips {
    uint64_t r[32], hi, lo;
    uint64_t f[32];                     // FR=0: the even one holds a pair, the odd register in its upper half
    uint32_t fcr31, pc;
    uint32_t target;                    // where to go after the instruction at pc, if in_slot: that one is a branch's delay slot
    bool     in_slot;
    uint32_t cp0[32], llbit;

    uint8_t *ram;                       // words in the host's order: the byte of address a is at a ^ 3
    const uint8_t *prg, *bios;
    uint32_t *page;                     // 1 M entries: physical page and PAGE_ bits, 0 without a translation
    tlb_t    tlb[TLB_ENTRIES];
    uint32_t tlb_at[TLB_ENTRIES][2], tlb_n[TLB_ENTRIES][2];    // the pages each half has in the table
    uint32_t tlb_seed;                  // for tlbwr

    // devices: a is physical and word aligned, mask names the bytes taking part
    uint32_t (*io_read)(mips_t *, uint32_t a, uint32_t mask);
    void     (*io_write)(mips_t *, uint32_t a, uint32_t v, uint32_t mask);
    uint32_t (*count)(mips_t *);        // Count now; Random comes from it
    void     (*timer_changed)(mips_t *);    // Count or Compare written
    void     *host;
    // For a wait loop that is to be skipped (dyn_idle): its n device reads, `times` more. False: they may not be left out. 0: none may
    bool     (*skip_reads)(mips_t *, const uint32_t *a, uint32_t n, uint32_t times);
    // tile memory as RAM: if not 0, SHADOW_SIZE bytes for SHADOW_BASE, words in the host's order as RAM is, then a byte for every 64 that is set when they are written.
    // The callbacks do not see it then: what is changed is sent before the next thing that it has to come before
    uint8_t  *shadow;
    uint32_t tile_pages[SHADOW_SIZE >> 17];     // a bit for every 4 KB of it that may have marks. Whoever clears them calls dyn_tiles_taken

    // the recompiler's
    int32_t  budget;                    // instructions left. A callback that makes something due earlier lowers it
    uint32_t steps, hint, waiting, stale;   // instructions to interpret next; a load or store to look at again; at the start of a wait loop;
                                        // the block at pc is not the code there now
    int32_t  idle; uint32_t idling;     // arrivals at a dyn_idle address before it is looked at; it is to be looked at
    uint32_t cond;                      // a branch's condition or target, over its slot
    void *jumps;                        // the recompiler's table for jumps to a register
    uint32_t sign[2];                   // on leaving: registers (32 HI, 33 LO) whose upper half in r[] is stale, being the lower half's sign
    uint64_t tmp;
    uint32_t *direct_rd, *direct_wr;    // a page's host address less its own, for ROM and tile memory once used; 0 if not known
    uint32_t mark;                      // the mark of the 64 bytes at host address h is at mark + h / 64
    uint32_t tlb_changes;

    const char *stop;                   // set when the program does something not modelled
};

bool     mips_init(mips_t *s);                      // allocates the page table; the memories and callbacks are the caller's
void     mips_reset(mips_t *s);
void     mips_step(mips_t *s);                      // one instruction, no interrupt check
void     mips_set_irq(mips_t *s, uint32_t bit, bool on);
bool     mips_irq_pending(const mips_t *s);         // and enabled, and not between a branch and its delay slot
void     mips_take_irq(mips_t *s);
void     mips_tlb_map(mips_t *s, int i);            // puts entry i in the page table
void     mips_set_fcr31(mips_t *s, uint32_t v);     // and the host's rounding mode

uint32_t mips_fetch(const mips_t *s, uint32_t va);  // 0 without a translation
uint32_t mips_phys_rd32(mips_t *s, uint32_t a);     // for DMA
void     mips_phys_wr32(mips_t *s, uint32_t a, uint32_t v);
