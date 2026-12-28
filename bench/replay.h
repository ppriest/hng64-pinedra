// SPDX-License-Identifier: GPL-3.0-or-later
// A window of MAME's VR4300 replayed on the board's logic: every device access must be MAME's, in its order. Fed back from MAME are the
// interrupts, Count, Random and Cause, and the reads that another chip or the time decides. All other reads must have the board's value.
#pragma once
#include "../src/machine/machine.h"

typedef struct { uint32_t rw, addr, mask, data; } access_t;

typedef struct {
    mips_t   cpu;
    access_t *io; uint32_t nio, io_at;
    uint32_t *irq; uint32_t nirq, irq_at;       // instruction numbers an interrupt comes before
    uint32_t *fed; uint32_t nfed, fed_at;       // results of the MFC0s that is_fed() names
    machine_t *board;
    uint8_t  *known;                            // a bit a byte: the board's copy has been written, or taken from MAME's first read
    uint32_t checked, learnt, others;           // reads: equal to the board's, first ones, other chips'
    uint32_t insns;                             // in the window
    bool     fail;
} replay_t;

void replay_open(replay_t *r, const char *win, const char *roms);   // at the window's start
void replay_save_events(const replay_t *r, const char *win);
bool replay_load_events(replay_t *r, const char *win);
bool replay_end(replay_t *r, const char *win);  // RAM and state against MAME's at the window's end; prints what differs
bool is_fed(uint32_t insn);                     // MFC0 of something that depends on time
uint32_t replay_read(mips_t *s, uint32_t a, uint32_t mask);     // the CPU's callbacks
bool     replay_skip(mips_t *s, const uint32_t *a, uint32_t n, uint32_t times);     // of the 3D status only; MAME has to have made them all
void     replay_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask);
