// SPDX-License-Identifier: GPL-3.0-or-later
#include "replay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *load(const char *dir, const char *name, size_t size) {
    char p[600]; snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
    uint8_t *b = malloc(size); if (!b || fread(b, 1, size, f) != size) { fprintf(stderr, "%s: short\n", p); exit(1); }
    fclose(f); return b;
}
bool is_fed(uint32_t i) {
    uint32_t c = i >> 11 & 31;
    return i >> 22 == 0x100 && (i >> 16 & 31) && (c == CP0_COUNT || c == CP0_RANDOM || c == CP0_CAUSE);
}

static uint32_t count(mips_t *s) { (void)s; return 0; }

// ------------------------------------------------------------------------------------------- state
typedef struct { uint64_t v[256]; uint32_t n; } item_t;
static bool item(FILE *f, const char *name, item_t *it) {          // a line of window.lua's state(): name, count, values
    static char b[8192];
    rewind(f);
    while (fgets(b, sizeof b, f)) {
        size_t n = strlen(name);
        if (strncmp(b, name, n) || b[n] != ' ') continue;
        char *p = b + n; it->n = (uint32_t)strtoul(p, &p, 10);
        for (uint32_t i = 0; i < it->n; i++) it->v[i] = strtoull(p, &p, 16);
        return true;
    }
    return false;
}
static void state(const char *win, const char *name, mips_t *s) {
    char p[600], k[64]; snprintf(p, sizeof p, "%s/%s", win, name);
    FILE *f = fopen(p, "r"); if (!f) { perror(p); exit(1); }
    item_t it; bool ok = true;
    ok &= item(f, "0/m_core->r", &it); memcpy(s->r, it.v, 256); s->lo = it.v[32]; s->hi = it.v[33];
    ok &= item(f, "0/m_core->cpr", &it); for (int i = 0; i < 32; i++) { s->cp0[i] = (uint32_t)it.v[i]; s->f[i] = it.v[32 + i]; }
    ok &= item(f, "0/m_core->ccr", &it); mips_set_fcr31(s, (uint32_t)it.v[63]);
    ok &= item(f, "0/m_core->pc", &it); s->pc = (uint32_t)it.v[0];
    ok &= item(f, "0/m_core->llbit", &it); s->llbit = (uint32_t)it.v[0];
    ok &= item(f, "0/m_tlb_seed", &it); s->tlb_seed = (uint32_t)it.v[0];
    for (int i = 0; i < TLB_ENTRIES && ok; i++) {
        snprintf(k, sizeof k, "%X/m_tlb[tlbindex].page_mask", i); ok &= item(f, k, &it); s->tlb[i].mask = (uint32_t)it.v[0];
        snprintf(k, sizeof k, "%X/m_tlb[tlbindex].entry_hi", i); ok &= item(f, k, &it); s->tlb[i].hi = (uint32_t)it.v[0];
        snprintf(k, sizeof k, "%X/m_tlb[tlbindex].entry_lo", i); ok &= item(f, k, &it); s->tlb[i].lo[0] = (uint32_t)it.v[0]; s->tlb[i].lo[1] = (uint32_t)it.v[1];
    }
    if (!ok) { fprintf(stderr, "%s: an item is missing\n", p); exit(1); }
    fclose(f);
}

// the files are MAME's bytes in the MIPS's order
static uint8_t *words(uint8_t *p, uint32_t n) { for (uint32_t i = 0; i < n; i += 4) { uint32_t v; memcpy(&v, p + i, 4); v = __builtin_bswap32(v); memcpy(p + i, &v, 4); } return p; }

void replay_open(replay_t *r, const char *win, const char *roms) {
    memset(r, 0, sizeof *r);
    mips_t *s = &r->cpu; if (!mips_init(s)) exit(1);
    mips_reset(s);
    s->ram = words(load(win, "ram0.bin", MIPS_RAM_SIZE), MIPS_RAM_SIZE); s->prg = words(load(roms, "prg.bin", MIPS_PRG_SIZE), MIPS_PRG_SIZE); s->bios = words(load(roms, "bios.bin", MIPS_BIOS_SIZE), MIPS_BIOS_SIZE);
    r->board = malloc(sizeof *r->board); r->known = calloc(1u << 26, 1); if (!r->board || !r->known) exit(1);
    machine_init(r->board, s, 50000000, calloc(1, 0x200000)); machine_reset(r->board);
    s->io_read = replay_read; s->io_write = replay_write; s->skip_reads = replay_skip; s->count = count; s->host = r;
    state(win, "state0.txt", s);
    for (int i = 0; i < TLB_ENTRIES; i++) mips_tlb_map(s, i);
    char p[600]; snprintf(p, sizeof p, "%s/io.txt", win);
    FILE *f = fopen(p, "r"); if (!f) { perror(p); exit(1); }
    char b[64]; uint32_t cap = 0; access_t e;
    while (fgets(b, sizeof b, f) && sscanf(b + 1, " %x %x %x", &e.addr, &e.mask, &e.data) == 3) {
        if (r->nio == cap) r->io = realloc(r->io, (cap = cap ? cap * 2 : 4096) * sizeof *r->io);
        e.rw = (uint32_t)b[0]; r->io[r->nio++] = e;
    }
    fclose(f);
}

bool replay_end(replay_t *r, const char *win) {
    static mips_t m; const mips_t *s = &r->cpu; bool ok = true;
    uint32_t fcr = s->fcr31; mips_init(&m); state(win, "state1.txt", &m); mips_set_fcr31(&r->cpu, fcr);
#define SAME(what, a, b) do { uint64_t a_ = (a), b_ = (b); if (a_ != b_) { ok = false; fprintf(stderr, "end: %s MAME %llX, here %llX\n", what, (unsigned long long)a_, (unsigned long long)b_); } } while (0)
    char n[32];
    for (int i = 0; i < 32; i++) {
        snprintf(n, sizeof n, "r%d", i); SAME(n, m.r[i], s->r[i]); snprintf(n, sizeof n, "f%d", i); SAME(n, m.f[i], s->f[i]);
        uint32_t skip = i == CP0_CAUSE ? 0xfc00 : 0;                        // the interrupt lines are the board's
        snprintf(n, sizeof n, "cp0 %d", i); SAME(n, m.cp0[i] & ~skip, s->cp0[i] & ~skip);
    }
    SAME("hi", m.hi, s->hi); SAME("lo", m.lo, s->lo); SAME("fcr31", m.fcr31, s->fcr31); SAME("pc", m.pc, s->pc);
    SAME("llbit", m.llbit, s->llbit); SAME("tlb seed", m.tlb_seed, s->tlb_seed);
    if (memcmp(m.tlb, s->tlb, sizeof m.tlb)) { ok = false; fprintf(stderr, "end: the TLB differs\n"); }
    if (r->io_at != r->nio) { ok = false; fprintf(stderr, "end: %u of MAME's %u device accesses made\n", r->io_at, r->nio); }
    uint8_t *ram = words(load(win, "ram1.bin", MIPS_RAM_SIZE), MIPS_RAM_SIZE); uint32_t bad = 0;
    for (uint32_t a = 0; a < MIPS_RAM_SIZE; a += 4) if (memcmp(ram + a, s->ram + a, 4) && bad++ < 4) fprintf(stderr, "end: RAM %06X MAME %02X%02X%02X%02X, here %02X%02X%02X%02X\n", a,
        ram[a + 3], ram[a + 2], ram[a + 1], ram[a], s->ram[a + 3], s->ram[a + 2], s->ram[a + 1], s->ram[a]);
    if (bad) { ok = false; fprintf(stderr, "end: %u words of RAM differ\n", bad); }
    free(ram); free(m.page); return ok;
}

// events.bin: instructions, interrupts, fed values
void replay_save_events(const replay_t *r, const char *win) {
    char p[600]; snprintf(p, sizeof p, "%s/events.bin", win);
    FILE *f = fopen(p, "wb"); if (!f) { perror(p); exit(1); }
    uint32_t h[3] = { r->insns, r->nirq, r->nfed };
    fwrite(h, 4, 3, f); fwrite(r->irq, 4, r->nirq, f); fwrite(r->fed, 4, r->nfed, f); fclose(f);
}
bool replay_load_events(replay_t *r, const char *win) {
    char p[600]; snprintf(p, sizeof p, "%s/events.bin", win);
    FILE *f = fopen(p, "rb"); uint32_t h[3];
    if (!f || fread(h, 4, 3, f) != 3) return false;
    r->insns = h[0]; r->nirq = h[1]; r->nfed = h[2]; r->irq = malloc(4 * h[1] + 4); r->fed = malloc(4 * h[2] + 4);
    bool ok = fread(r->irq, 4, h[1], f) == h[1] && fread(r->fed, 4, h[2], f) == h[2];
    fclose(f); return ok;
}
