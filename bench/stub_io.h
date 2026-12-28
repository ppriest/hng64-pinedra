// SPDX-License-Identifier: GPL-3.0-or-later
// Devices for timing: reads give MAME's values in order, writes go to a buffer.
#pragma once
#include "replay.h"
extern uint32_t stub_at; extern uint64_t *stub_fed;
void     stub_open(const replay_t *r);
uint32_t stub_read(mips_t *s, uint32_t a, uint32_t mask);
bool     stub_skip(mips_t *s, const uint32_t *a, uint32_t n, uint32_t times);
void     stub_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask);
