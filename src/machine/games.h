// SPDX-License-Identifier: GPL-3.0-or-later
// What is known of single games.
#pragma once
#include <stdint.h>

// For dyn_idle: the wait for the vblank interrupt that copies one of 16 pad records and reads the 3D status every round
static const uint32_t game_idle[] = { 0x800c1d34 /* sams64 */, 0x80102f94 /* sams64_2 */ };
