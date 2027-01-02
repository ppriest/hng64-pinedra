// SPDX-License-Identifier: GPL-3.0-or-later
// VR4300 to ARMv7-A recompiler. The state is that of the interpreter after every dyn_run.
#pragma once
#include "mips.h"

typedef struct { uint32_t blocks, insns, code_bytes, cold_bytes, flushes, page_faults, interpreted, entries, hints, wide, waited, loops, idles; } dyn_stats_t;
extern dyn_stats_t dyn_stats;
extern bool dyn_dump;                   // the ARM code of every block to stderr, as .word lines

// Where a game's main loop waits for an interrupt with more than a loop of loads, up to four addresses. A wrong one does no harm: rounds are only
// left out if they are found to repeat. Set them before dyn_reset
extern uint32_t dyn_idle[4];
extern bool dyn_idle_check;             // for checks: every round that is left out because it is known is done once by the interpreter and compared

uint8_t *dyn_alloc_ram(void);           // the RAM has to come from here: at the host address 0x80000000, the game's own
void     dyn_init(void);
void     dyn_reset(void);               // forget every translation
void     dyn_mark_devices(uint32_t phys, uint32_t bytes, bool on);     // for checks: as if every access there had found something else than RAM
void     dyn_run(mips_t *s, int32_t n); // for a budget of n, taking enabled interrupts. mips_ran() says how much it was
extern bool dyn_late;                   // the last block is finished, as MAME does, so a run is up to a block too long; else the end is exact to an instruction

void dyn_direct(mips_t *s);             // at every start, and after what may have changed the TLB
void dyn_direct_forget(void);
void dyn_tiles_taken(mips_t *s);        // the marks of tile memory are clear: the next write to a page comes through dyn_store and sets its bit in tile_pages
bool dyn_load(mips_t *s, uint32_t va, uint32_t op);
bool dyn_store(mips_t *s, uint32_t va, uint32_t op);

// for a profile: the block that the host address is in, 0 if none; its code from *from to *to
uint32_t dyn_where(uintptr_t host, uint32_t **from, uint32_t **to);
