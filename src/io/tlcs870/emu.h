// SPDX-License-Identifier: GPL-3.0-or-later
// The few MAME definitions the ported files use (PROVENANCE.md).
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>

union PAIR { struct { uint16_t l, h; } w; uint32_t d; };       // little-endian hosts only

void logerror(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
