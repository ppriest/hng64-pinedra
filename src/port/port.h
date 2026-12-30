// SPDX-License-Identifier: GPL-3.0-or-later
// The game: the CPU side on the recompiler, the core at the other end of the link, the sound board on its thread.
#pragma once
#include "../machine/system.h"
#include "games.h"
#include <signal.h>

typedef struct { uint8_t *prg, *bios; const uint8_t *samples, *mcu; } port_roms;       // prg and bios: as 32-bit words
// ns of the frame: running, waiting for the 3D, for the vblank; answer: from the vblank until the core had taken its VBLANK
// again: vblanks for which the last picture was sent again. unseen: the picture came too late for its vblank, the next one takes its place
typedef struct { int64_t cpu, waited, vblank, answer; uint32_t missed, again; bool unseen; } port_times;
extern system_t *port_system;
extern const volatile sig_atomic_t *port_stop;      // ends a wait for the 3D
bool port_open(const game_t *g, const port_roms *r);
bool port_reset(const uint8_t nvram[0x4000], uint32_t mhz, int sound_cpu, int sound_priority);     // power-on, in a new session of the link
bool port_frame(port_times *t);                     // from one vblank to the next. false: the core has none any more, or the CPU has stopped (port_system->cpu.stop)
