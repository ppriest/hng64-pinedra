// SPDX-License-Identifier: GPL-3.0-or-later
// Pads, sticks, keys and the mouse from the core's input ring, as the I/O MCU's ports.
#pragma once
#include "games.h"
#include <stdbool.h>

void input_open(void);                  // events from now on
bool input_pressed(void);               // a key, a mouse button or a pad's button since then. Reads the ring without taking anything
void input_poll(inputs_t kind, uint8_t in[8], uint8_t analog[8]);       // once a frame: MAME's IN0-IN7, 0 when pressed, and AN0-AN7
bool input_used(inputs_t kind, int button);        // whether a pad's button 0-11, A, B, X, Y, L, R, Select, Start, L2, R2, L3, R3, does something
bool input_paused(void);                // Pause toggles it
bool input_overlay(void);               // F9 toggles it
bool input_quit(void);                  // the OSD's Quit was chosen since input_open
