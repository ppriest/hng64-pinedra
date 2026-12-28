// SPDX-License-Identifier: GPL-3.0-or-later
// Reached from recompiled code: see src/mips/access.c for how it is built.
#include "stub_io.h"
#include "../src/machine/machine.h"

uint32_t stub_at; uint64_t *stub_fed;
static uint32_t reads[1 << 19], nreads, buf[1 << 14], dma[3];

void stub_open(const replay_t *r) {
    // reads that a DMA or nothing else than the CPU makes come in the log's order
    nreads = 0; for (uint32_t i = 0; i < r->nio; i++) if (r->io[i].rw == 'R' && nreads < 1 << 19 && !(r->cpu.shadow && r->io[i].addr - SHADOW_BASE < SHADOW_SIZE)) reads[nreads++] = r->io[i].data;
    stub_at = 0;
}
uint32_t stub_read(mips_t *s, uint32_t a, uint32_t mask) { (void)s; (void)a; (void)mask; return stub_at < nreads ? reads[stub_at++] : 0; }
bool stub_skip(mips_t *s, const uint32_t *a, uint32_t n, uint32_t times) {
    (void)s; for (uint32_t k = 0; k < n; k++) if (a[k] >> 16 != 0x2030) return false;
    stub_at += n * times; return true;
}
void stub_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) {
    if (a >> 8 == 0x1f7012) {                           // DMA works, as the game reads what it brings
        int c = a == 0x1f701204 ? 0 : a == 0x1f701214 ? 1 : a == 0x1f701224 ? 2 : -1;
        if (c >= 0) dma[c] = v;
        if (c == 2) for (; (int32_t)dma[2] >= 0; dma[2]--, dma[0] += 4, dma[1] += 4) mips_phys_wr32(s, dma[1], mips_phys_rd32(s, dma[0]));
        return;
    }
    if (a == 0x1f70111c) mips_set_irq(s, CAUSE_IP2, false);
    uint32_t *p = &buf[(a ^ a >> 14) >> 2 & 0x3fff]; *p = (*p & ~mask) | (v & mask);
}
