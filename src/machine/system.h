// SPDX-License-Identifier: GPL-3.0-or-later
// The whole CPU side: the VR4300 on its board, the I/O MCU and the sound board, in one order of time.
#pragma once
#include "machine.h"
#include "../io/iomcu.h"

typedef struct {
    uint32_t clock;                         // of the VR4300, Hz: 100 MHz is the board's, 50 MHz MAME's
    uint32_t sound_div;                     // of the V33's 32 MHz: 2, or 1 as in MAME
    uint32_t mcu_step, sound_step;          // how far the VR4300 may be ahead of them, in its clocks
    uint32_t command_wait;                  // clocks for which the VR4300 stands still after a sound command. MAME: 5 us, so that its V53 catches up
    const uint8_t *samples, *mcu_rom;
    uint32_t mcu_ahead;                     // the MCU runs this far ahead at each command: bbust2 overwrites its only set-up command if a vblank comes within about 25 us
    uint32_t mcu_idle;                      // not 0: mcu_step is this, but for 2 ms after a command and 1 ms after a read of the shared RAM, when the game may be waiting for the MCU
    bool     sound_apart;                   // the board is on its thread (sound/thread.h), which the caller starts after system_init and system_reset
} system_config;

typedef struct {
    machine_t m;                            // first
    mips_t    cpu;                          // the caller sets its RAM and ROM
    iomcu_io  io;
    system_config cfg;
    uint64_t  mcu_at, sound_at;             // when they are to come level at the latest
    uint64_t  mcu_off;                      // when the command's interrupt line goes off, 0: it is off
    bool      mcu_asked; uint64_t mcu_fine; // until then mcu_step
    uint32_t  sound_asked;                  // events since they last came level: bits of 1 << SND_x
    void      (*run)(mips_t *, int32_t);    // dyn_run
    void      (*before_mcu)(void *host, uint64_t to); void *host;   // for the inputs
} system_t;

void system_init(system_t *s, const system_config *c);
void system_reset(system_t *s);
void system_level(system_t *s);             // the other two run up to the VR4300's time; sound_apart: the thread may
void system_slice(system_t *s, uint64_t until);     // one run of the VR4300, at most to `until`, and what comes due by it
