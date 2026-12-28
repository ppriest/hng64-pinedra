// SPDX-License-Identifier: GPL-3.0-or-later
// The VR4300's physical bus: RAM and ROM here, the rest through the callbacks.
#pragma once
#include "mips.h"
#include <string.h>

// RAM, ROM and the tile shadow are held as words in the host's order: the byte of MIPS address a is at a ^ 3
static inline uint32_t word_at(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline void put_word(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static inline const uint8_t *rom(const mips_t *s, uint32_t a) {
    if (a - 0x04000000 < MIPS_PRG_SIZE) return s->prg + (a - 0x04000000);
    if (a - 0x1fc00000 < MIPS_BIOS_SIZE) return s->bios + (a - 0x1fc00000);
    return 0;
}
static inline bool shadowed(const mips_t *s, uint32_t a) { return a - SHADOW_BASE < SHADOW_SIZE && s->shadow; }
static uint32_t rd(mips_t *s, uint32_t a, uint32_t mask) {
    const uint8_t *p = a < MIPS_RAM_SIZE ? s->ram + a : rom(s, a);
    if (p) return word_at(p);
    return shadowed(s, a) ? word_at(s->shadow + (a - SHADOW_BASE)) & mask : s->io_read(s, a, mask);
}
static void wr(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) {
    if (a < MIPS_RAM_SIZE) { uint8_t *p = s->ram + a; put_word(p, mask == ~0u ? v : (word_at(p) & ~mask) | (v & mask)); }
    else if (shadowed(s, a)) {
        a -= SHADOW_BASE; uint8_t *p = s->shadow + a; put_word(p, mask == ~0u ? v : (word_at(p) & ~mask) | (v & mask)); s->shadow[SHADOW_SIZE + a / 64] = 1; s->tile_pages[a >> 17] |= 1u << (a >> 12 & 31);
    }
    else if (!rom(s, a)) s->io_write(s, a, v, mask);
}
