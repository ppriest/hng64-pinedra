// SPDX-License-Identifier: GPL-3.0-or-later
// The core's end of the ring on ordinary memory, and beside it what the game's writes, one by one, would have shown. The two have to be equal for every
// picture line of the 2D, for every upload, and for the sprite list and the 3D's registers at every vblank.
#pragma once
#include <stdbool.h>
#include <stdint.h>

uint8_t *model_open(void);                  // the memory for link_attach
void model_alone(void);                     // no game beside it: VBLANK waits for the count at 0x2008, and nothing is compared
void model_timed(void);                     // the game beside it, and vblanks that come by themselves: VBLANK waits for the count at 0x2008, whose numbers may skip some
void model_status(void);                    // the words at 0x8000 and 0x8008
const uint32_t *model_memory(int target);
extern uint32_t model_setup[16];            // the set-up's words
void model_step(void);                      // link_attach's idle
void model_all(void);                       // everything in the ring
void model_load(int target, const uint8_t *big_endian);         // what the memories hold at the start
void model_write(uint32_t a, uint32_t v, uint32_t mask, uint32_t line, bool on_screen);     // the game's, at a physical address
void model_vblank(bool swap);
void model_skip_tiles(void);                // they are written past model_write: the caller compares model_tiles() at a vblank
const uint32_t *model_tiles(void);
typedef struct { uint64_t frames, uploads, lines, late, gates, again, unseen, commands, bad;       // late: lines with an earlier picture's number, which the core does not hold back. again: pictures shown again, unseen: pictures that came too late for their vblank
     char what[200]; } model_result;
extern model_result model;
