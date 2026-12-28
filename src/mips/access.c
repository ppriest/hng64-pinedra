// SPDX-License-Identifier: GPL-3.0-or-later
// Bus accesses for the recompiled code and for DMA. The recompiled code keeps the FPU registers live across these calls: on the ARM this file,
// machine.c and everything the board's callbacks reach are built with -mgeneral-regs-only, and must not call memcpy and the like.
#include "bus.h"
#include "dynarec.h"

uint32_t mips_phys_rd32(mips_t *s, uint32_t a) { return rd(s, a & ~3u, ~0u); }
void     mips_phys_wr32(mips_t *s, uint32_t a, uint32_t v) { wr(s, a & ~3u, v, ~0u); }

// ROM and tile memory get the generated code's direct way, a page at a time: to load with the first load, to store with the first store after
// dyn_tiles_taken. Forgotten when the TLB changes
static uint32_t direct_page[1024], store_page[1024]; static uint32_t ndirect, nstore, direct_tlb; static const void *direct_prg, *direct_shadow;
static uint32_t table_rd[1 << 20], table_wr[1 << 20];
void dyn_direct(mips_t *s) {
    s->direct_rd = table_rd; s->direct_wr = table_wr; s->mark = (uint32_t)(uintptr_t)s->shadow + SHADOW_SIZE - ((uint32_t)(uintptr_t)s->shadow >> 6);
    if (direct_tlb == s->tlb_changes && direct_prg == s->prg && direct_shadow == s->shadow) return;
    while (ndirect) table_rd[direct_page[--ndirect]] = 0;
    while (nstore) table_wr[store_page[--nstore]] = 0;
    direct_tlb = s->tlb_changes; direct_prg = s->prg; direct_shadow = s->shadow;
}
void dyn_direct_forget(void) { direct_prg = &ndirect; }   // no program is there
void dyn_tiles_taken(mips_t *s) { while (nstore) table_wr[store_page[--nstore]] = 0; for (uint32_t i = 0; i < SHADOW_SIZE >> 17; i++) s->tile_pages[i] = 0; }
static void direct(mips_t *s, uint32_t va, uint32_t e, bool st) {
    uint32_t a = e & ~0xfffu, v = va >> 12; const uint8_t *p = rom(s, a); bool tile = !p && shadowed(s, a);
    if (tile) p = s->shadow + (a - SHADOW_BASE);
    if (!p || a < MIPS_RAM_SIZE) return;
    uint32_t to = (uint32_t)(uintptr_t)p - (va & ~0xfffu);
    if (!st) { if (!table_rd[v] && ndirect < 1024) { direct_page[ndirect++] = v; table_rd[v] = to; } }
    else if (tile && !((uintptr_t)s->shadow & 63) && !table_wr[v] && nstore < 1024) { store_page[nstore++] = v; table_wr[v] = to; }
}

// op is the MIPS opcode; the value goes through s->tmp. False: no translation, nothing was done
bool dyn_load(mips_t *s, uint32_t va, uint32_t op) {
    uint32_t e = s->page[va >> 12], a = (e & ~0xfffu) | (va & 0xffc), v; int sh;
    if (!(e & PAGE_READ)) return false;
    direct(s, va, e, false);
    switch (op) {
    case 0x20: case 0x24: sh = 24 - 8 * (va & 3); v = rd(s, a, 0xffu << sh) >> sh; s->tmp = op == 0x20 ? (uint64_t)(int8_t)v : (uint8_t)v; return true;
    case 0x21: case 0x25: sh = va & 2 ? 0 : 16; v = rd(s, a, 0xffffu << sh) >> sh; s->tmp = op == 0x21 ? (uint64_t)(int16_t)v : (uint16_t)v; return true;
    case 0x37: case 0x35: a &= ~7u; v = rd(s, a, ~0u); s->tmp = (uint64_t)v << 32 | rd(s, a + 4, ~0u); return true;
    case 0x27: s->tmp = rd(s, a, ~0u); return true;
    default: s->tmp = (uint64_t)(int32_t)rd(s, a, ~0u); return true;
    }
}
// SDL and SDR of one doubleword, to any address: the accesses the two make, one after the other
static void part(mips_t *s, uint32_t a, uint64_t mask, uint64_t v) {
    if (mask >> 32) wr(s, a, (uint32_t)(v >> 32), (uint32_t)(mask >> 32));
    if ((uint32_t)mask) wr(s, a + 4, (uint32_t)v, (uint32_t)mask);
}
static bool store_pair(mips_t *s, uint32_t va) {
    uint32_t vb = va + 7, e = s->page[va >> 12], f = s->page[vb >> 12]; int i = 8 * (va & 7), j = 8 * (~vb & 7); uint64_t v = s->tmp;
    if (!(e & f & PAGE_WRITE)) return false;
    part(s, (e & ~0xfffu) | (va & 0xff8), ~0ull >> i, v >> i); s->budget--;
    part(s, (f & ~0xfffu) | (vb & 0xff8), ~0ull << j, v << j); s->budget++;
    return true;
}
bool dyn_store(mips_t *s, uint32_t va, uint32_t op) {
    if (op == 0x2c) return store_pair(s, va);
    uint32_t e = s->page[va >> 12], a = (e & ~0xfffu) | (va & 0xffc), v = (uint32_t)s->tmp; int sh;
    if (!(e & PAGE_WRITE)) return false;
    direct(s, va, e, true);
    switch (op) {
    case 0x28: sh = 24 - 8 * (va & 3); wr(s, a, (v & 0xff) << sh, 0xffu << sh); return true;
    case 0x29: sh = va & 2 ? 0 : 16; wr(s, a, (v & 0xffff) << sh, 0xffffu << sh); return true;
    case 0x3f: case 0x3d: a &= ~7u; wr(s, a, (uint32_t)(s->tmp >> 32), ~0u); wr(s, a + 4, (uint32_t)s->tmp, ~0u); return true;
    default: wr(s, a, v, ~0u); return true;
    }
}
