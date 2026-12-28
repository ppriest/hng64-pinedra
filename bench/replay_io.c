// SPDX-License-Identifier: GPL-3.0-or-later
// The device accesses of a replay. Reached from recompiled code: see src/mips/access.c for how it is built.
#include "replay.h"
#include <stdio.h>

static access_t *take(replay_t *r, uint32_t rw, uint32_t a, uint32_t mask, uint32_t v) {
    access_t *e = &r->io[r->io_at];
    if (r->io_at < r->nio && e->rw == rw && e->addr == a && e->mask == mask && (rw == 'R' || !((e->data ^ v) & mask))) { r->io_at++; return e; }
    if (!r->fail) {
        fprintf(stderr, "device %c %08X/%08X %08X at pc %08X, ", rw, a, mask, v, r->cpu.pc);
        if (r->io_at < r->nio) fprintf(stderr, "MAME's access %u is %c %08X/%08X %08X\n", r->io_at, e->rw, e->addr, e->mask, e->data); else fprintf(stderr, "MAME has no more\n");
    }
    r->fail = true; return 0;
}
static bool other_chip(uint32_t a) {        // interrupt level, clock chip, I/O MCU, sound CPU, network CPU, the beam
    return a == 0x1f701104 || a - 0x1f702100 < 0x80 || a - 0x1f808000 < 0x800 || a == 0x68000004 || a >= 0xc0000000 || a == 0x20208048;
}
static uint32_t unknown(replay_t *r, uint32_t a, uint32_t mask) {      // the bytes of mask not seen before, as a mask; they are known from now on
    uint8_t *p = &r->known[(a >> 28) << 22 | (a >> 2 & 0x3fffff)]; uint32_t n = 0;
    for (int b = 0; b < 4; b++) if (mask >> 8 * b & 0xff) { if (!(*p >> b & 1)) n |= 0xffu << 8 * b; *p |= (uint8_t)(1 << b); }
    return n;
}
uint32_t replay_read(mips_t *s, uint32_t a, uint32_t mask) {
    replay_t *r = s->host; access_t *e = take(r, 'R', a, mask, 0);
    if (!e) return 0;
    if (other_chip(a)) { r->others++; return e->data; }
    uint32_t v = machine_read(r->board, a, mask);
    bool ram = a >> 16 == 0x1f70 ? a < 0x1f701100 : a >> 16 == 0x1f80 || a >> 28 == 2 || a >> 28 == 3 || a >> 28 == 6;
    uint32_t n = ram ? unknown(r, a, mask) : 0;
    if ((v ^ e->data) & n) {
        r->learnt++; s->host = r->board;        // straight into the board: this is not an access
        machine_write(r->board, a, e->data, n); s->host = r;
        v = machine_read(r->board, a, mask);
    }
    if ((v ^ e->data) & mask) { if (!r->fail) fprintf(stderr, "read %u of %08X/%08X at pc %08X: MAME %08X, the board %08X\n", r->io_at - 1, a, mask, s->pc, e->data, v); r->fail = true; }
    else r->checked++;
    return e->data;
}
bool replay_skip(mips_t *s, const uint32_t *a, uint32_t n, uint32_t times) {
    replay_t *r = s->host; uint32_t at = r->io_at;
    if (at < n || at + (uint64_t)n * times > r->nio) return false;
    for (uint32_t k = 0; k < n * times; k++) {
        const access_t *e = &r->io[at + k], *was = &r->io[at - n + k % n];
        if (e->rw != 'R' || e->addr != a[k % n] || e->addr >> 16 != 0x2030 || e->mask != was->mask || e->data != was->data) return false;
    }
    r->io_at += n * times; r->checked += n * times; return true;
}
void replay_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) {
    replay_t *r = s->host;
    if (!take(r, 'W', a, mask, v)) return;
    unknown(r, a, mask);
    machine_write(r->board, a, v, mask);        // DMA and the sprite clear registers come back here
}
