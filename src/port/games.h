// SPDX-License-Identifier: GPL-3.0-or-later
// What differs between the sets: MAME's names, the inputs, the regions of video.bin (tools/rom_images.py) in MB, and the 3D's flags (docs/INTERFACE.md, target 8).
#pragma once
#include <stdint.h>

typedef enum { INPUT_FIGHT = 1, INPUT_DRIVE, INPUT_SHOOT } inputs_t;        // also the I/O board's number that MAME gives the program
typedef struct { const char *name; inputs_t inputs; uint32_t scrtile, sprtile, textures, verts, flags, depth; } game_t;     // depth: vblanks from the game's frame to its picture (port.c). 2 where every second frame takes more than one: 23.5 ms and 5.9 ms on the board
enum { FLAG_SAMSHO = 1, FLAG_ROADEDGE = 2 };
static const game_t GAMES[] = {
    { "sams64",   INPUT_FIGHT, 32, 32, 16, 24, FLAG_SAMSHO, 2 }, { "sams64_2", INPUT_FIGHT, 64, 64, 16, 24, FLAG_SAMSHO, 2 }, { "fatfurwa", INPUT_FIGHT, 64, 64, 16, 12, 0, 1 },
    { "buriki",   INPUT_FIGHT, 64, 64, 16, 12, 0, 1 },           { "roadedge", INPUT_DRIVE, 16, 16, 16, 12, FLAG_ROADEDGE, 1 }, { "xrally", INPUT_DRIVE, 16, 16, 16, 12, 0, 1 },
    { "bbust2",   INPUT_SHOOT, 16, 32, 16, 12, 0, 1 } };
