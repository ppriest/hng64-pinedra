// SPDX-License-Identifier: GPL-3.0-or-later
// What the game writes to the video hardware, to the command ring, a picture at a time. Each word goes once between two points that matter, with its last value:
//   an upload       the display list and the 3D registers go before it
//   a split        a video register that changes while the picture is on screen goes behind a LINE command, and all 2D writes before it go before that
//   the vblank      everything goes before it
#pragma once
#include "../machine/machine.h"

typedef struct { uint32_t vblanks, uploads, lines, writes, copies, copied, commands, waits, again; } send_stats_t;   // copied: words. waits: for the core to have read old data. again: pictures sent again
extern send_stats_t send_stats;
typedef struct { uint32_t scrtile, scrtile_size, sprtile, sprtile_size, textures, textures_size, verts, verts_size, flags; } send_regions;     // the ROMs' addresses in the core's memory

void send_open(machine_t *m);               // takes the machine's video callbacks. After link_open or link_session
void send_setup(const send_regions *r);     // the core starts, then gets all of the video memory as it is
// The machine's vblank ends the picture; one of these follows it:
void send_picture(uint16_t vblank, bool in_time);       // the picture, shown up to that vblank. Not in time: the one before has been sent again for this vblank, so its splits are left out and its 2D is the next picture's start
// While the core has no new picture:
void send_again(uint16_t frame);            // the last picture's splits, for the vblank `frame` that has just been. Nothing if it had none
void send_gate(uint16_t vblank);            // what follows waits for that vblank
