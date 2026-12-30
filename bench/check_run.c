// SPDX-License-Identifier: GPL-3.0-or-later
// check_run <set> [frames]: the whole CPU side from power-on beside MAME's record of the same run (tools/ref.py), and the ring into a model of the core. Every write outside RAM has to be MAME's, in
// its order, and every read of the same place; interrupts come at the instruction where MAME's recompiler took them. Reads that another chip or the time
// decides get MAME's value; how many of them were different here is counted.
#include "../src/machine/system.h"
#include "../src/mips/dynarec.h"
#include "../src/machine/games.h"
#include "../src/host/link.h"
#include "../src/host/send.h"
#include "core_model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { uint32_t a, d, m; } rec_t;
typedef struct { uint64_t clock; uint32_t epc; } irq_t;
typedef struct { int64_t t; uint8_t kind, n, v; } input_t;
static rec_t *rec; static size_t nrec, at; static irq_t *irq; static size_t nirq, qi; static input_t *input; static size_t ninput, ii;
static system_t *sys; static bool failed, held; static uint32_t frame; static uint64_t reads, writes; static const char *set;
static int entry = 28;                      // clocks from an interrupt to the last one MAME had counted when the handler reads the level

static struct { uint32_t a; uint64_t n, bad; uint32_t frame; } other[64]; static int nother;
static long late[64], early[128], taken, slips; static int64_t most;
static uint64_t visit, round_; static size_t visit_of;       // the clock here can be 2 behind MAME's; in a loop shorter than that allows, 1. It is set to MAME's at each interrupt
static void *load(const char *dir, const char *name, size_t *size) {
    char p[600]; snprintf(p, sizeof p, "work/%s-%s/%s", dir, set, name); FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
    fseek(f, 0, SEEK_END); 
#ifdef _WIN32
    size_t n = (size_t)_ftelli64(f);
#else
    size_t n = (size_t)ftello(f);
#endif
    rewind(f); void *b = malloc(n + 4); if (!b || fread(b, 1, n, f) != n) { fprintf(stderr, "%s: short\n", p); exit(1); }
    fclose(f); if (size) *size = n; return b;
}
static uint8_t *words(uint8_t *p, uint32_t n) { for (uint32_t i = 0; i < n; i += 4) { uint32_t v; memcpy(&v, p + i, 4); v = __builtin_bswap32(v); memcpy(p + i, &v, 4); } return p; }
static uint32_t bytes(uint32_t m) { return (m & 1 ? 0xffu : 0) | (m & 2 ? 0xff00u : 0) | (m & 4 ? 0xff0000u : 0) | (m & 8 ? 0xff000000u : 0); }

static void fail(const char *what, uint32_t a, uint32_t v, uint32_t mask) {
    if (failed) return;
    failed = true; printf("%s: DIFFERS in frame %u, clock %llu, record %zu, pc %08X: %s %08X/%08X %08X\n", set, frame, (unsigned long long)machine_time(&sys->m), at, sys->cpu.pc, what, a, mask, v);
    for (size_t i = at > 4 ? at - 4 : 0; i < at + 4 && i < nrec; i++) printf("  %s %08X %08X %X\n", i == at ? "MAME >" : "      ", rec[i].a, rec[i].d, rec[i].m);
    mips_stop(&sys->cpu);
}
static void enter(void) {                   // a read of the level: the interrupt has to be the same
    if (qi >= nirq) return;
    int64_t d = (int64_t)(machine_time(&sys->m) - irq[qi].clock); if (sys->cpu.cp0[CP0_EPC] != irq[qi].epc) { fprintf(stderr, "%s: frame %u, interrupt %zu taken at %08X, by MAME at %08X\n", set, frame, qi, sys->cpu.cp0[CP0_EPC], irq[qi].epc); fail("interrupt", sys->cpu.cp0[CP0_EPC], irq[qi].epc, 0); }
    late[d < 0 ? 0 : d > 62 ? 63 : d + 1]++; qi++; taken++;
}
static const rec_t *next(uint32_t kind, uint32_t a, uint32_t v, uint32_t mask) {
    while (at < nrec && (rec[at].a & 3) > 1) { if ((rec[at].a & 3) == 2) enter(); else if ((rec[at].a & 0xff) == 3) frame = rec[at].a >> 8; at++; }
    if (failed) return 0;
    if (at >= nrec) { mips_stop(&sys->cpu); return 0; }
    const rec_t *r = &rec[at]; uint32_t m = bytes(r->m);
    if (r->a != (a | kind) || m != mask || (kind && (r->d ^ v) & mask)) { fail(kind ? "write" : "read", a, v, mask); return 0; }
    at++; return r;
}
static uint32_t io_read(mips_t *s, uint32_t a, uint32_t mask) {
    const rec_t *r = next(0, a, 0, mask); uint32_t v = machine_read(s->host, a, mask); reads++;
    if (!r) return v;
    bool chip = a == 0x1f701104 || a - 0x1f702100 < 0x80 || a - 0x1f808000 < 0x800 || a == 0x68000004 || a >= 0xc0000000 || a == 0x20208048, same = !((v ^ r->d) & mask);
    if (chip) {
        uint32_t k = a - 0x1f702100 < 0x80 ? 0x1f702100 : a - 0x1f808000 < 0x800 ? 0x1f808000 : a >= 0xc0000000 ? 0xc0000000 : a; int i = 0;
        while (i < nother && other[i].a != k) i++;
        if (i == nother) other[nother++].a = k;
        other[i].n++; if (!same && !other[i].bad++) other[i].frame = frame;
    } else if (!same) { at--; fail("read", a, v, mask); }
    return r->d;
}
static void io_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) {
    writes++; if (!next(1, a, v, mask)) return;
    uint32_t l = machine_line(s->host); model_write(a, v, mask, l, l < sys->m.first_blank); machine_write(s->host, a, v, mask);
}
static void (*send_vblank)(machine_t *, bool); static uint16_t sent;
static void vblank(machine_t *m, bool swap) { model_vblank(swap); send_vblank(m, swap); send_picture(++sent, true); model_all(); if (model.bad) fail(model.what, 0, 0, 0); }

// The one register that has the time itself: MAME's values where the game reads it, if there is a record (tools/mame/count.lua)
static uint32_t *counts, (*own_count)(mips_t *); static size_t ncount, ci; static int64_t count_off;
static uint32_t count(mips_t *s) {
    uint32_t v = own_count(s); if (ci >= ncount) return v;
    int64_t d = (int32_t)(counts[ci++] - v); if (d < 0) d = -d;
    if (d > count_off) count_off = d;
    return counts[ci - 1];
}
static bool enabled(const mips_t *s) { uint32_t sr = s->cp0[CP0_STATUS]; return (sr & (SR_IE | SR_EXL | SR_ERL)) == SR_IE && sr & CAUSE_IP2; }
// MAME's record says when each one is taken, so none is by itself
static void line(machine_t *m, bool on) { held = on; mips_set_irq(m->cpu, CAUSE_IP2, false); }
static void inputs(void *host, uint64_t to) {
    (void)host; int64_t t = (int64_t)(to * 8 / 50);
    for (; ii < ninput && input[ii].t <= t; ii++) { iomcu_run(input[ii].t); if (input[ii].kind == 1) sys->io.in[input[ii].n] = input[ii].v; else sys->io.analog[input[ii].n & 7] = input[ii].v; }
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    set = argv[1]; uint32_t frames = argc > 2 ? (uint32_t)atoi(argv[2]) : ~0u; size_t n; if (!strncmp(set, "sams", 4)) entry = 40;
    rec = load("ref", "ref.bin", &n); nrec = n / sizeof *rec; irq = malloc(sizeof *irq * (nrec / 64 + 100000)); input = malloc(sizeof *input * 100000);
    uint64_t high = 0; uint32_t was = 0;
    for (size_t i = 0; i < nrec; i++) {
        uint32_t a = rec[i].a, k = a >> 2 & 63;
        if ((a & 3) == 2) { uint32_t c = a >> 2; if (c < was) high += 1u << 30; was = c; irq[nirq++] = (irq_t){ high + c, rec[i].d }; }
        else if ((a & 3) == 3 && k) input[ninput++] = (input_t){ rec[i].d ? ((int64_t)rec[i].d + rec[i].m) / 2 : 0, (uint8_t)k, (uint8_t)(a >> 8), (uint8_t)(a >> 16) };
        else if ((a & 0xff) == 3 && a >> 8 >= frames) { nrec = i; break; }
    }
    sys = calloc(1, sizeof *sys); if (!mips_init(&sys->cpu)) return 1;
    sys->cpu.ram = dyn_alloc_ram();
    sys->cpu.prg = words(load("roms", "prg.bin", 0), MIPS_PRG_SIZE); sys->cpu.bios = words(load("roms", "bios.bin", 0), MIPS_BIOS_SIZE);
    system_config c = { 50000000, 1, 1536, 128, 250, load("snd", "samples.bin", 0), load("ref", "iomcu.bin", 0), 0 };
    mips_clocks = true; dyn_init(); memcpy(dyn_idle, game_idle, sizeof game_idle); dyn_reset(); system_init(sys, &c); sys->cpu.skip_reads = 0;
    sys->m.io_board = !strcmp(set, "roadedge") || !strcmp(set, "xrally") ? 2 : !strcmp(set, "bbust2") ? 3 : 1; sys->run = dyn_run; sys->before_mcu = inputs;
    memcpy(sys->m.nvram, load("ref", "nvram.bin", 0), sizeof sys->m.nvram);
    system_reset(sys);
    if (!link_attach(model_open(), 0x40000, model_step)) return 1;
    model_load(VT_VIDEO_REG, sys->m.video_reg); model_load(VT_3D_CTRL, sys->m.ctrl3d);
    send_open(&sys->m); send_setup(&(send_regions){ 0 }); send_vblank = sys->m.vblank; sys->m.vblank = vblank;
    sys->cpu.io_read = io_read; sys->cpu.io_write = io_write; sys->m.irq_line = line;
    { char p[600]; snprintf(p, sizeof p, "work/ref-%s/count/count.bin", set); FILE *f = fopen(p, "rb"); if (f) { fclose(f); counts = load("ref", "count/count.bin", &n); ncount = n / 4; } own_count = sys->cpu.count; sys->cpu.count = count; }
    clock_t t0 = clock(); mips_t *s = &sys->cpu; machine_t *m = &sys->m;
    uint64_t end = nirq ? irq[nirq - 1].clock + 1000000 : 0;    // a game that waits for the next interrupt touches nothing
    while (at < nrec && !failed && !s->stop && !(qi >= nirq && m->now > end)) {
        uint64_t e = qi < nirq ? irq[qi].clock - (uint32_t)entry : ~0ull;
        if (m->now + 100 < e) { system_slice(sys, e - 100); continue; }
        if (s->pc == irq[qi].epc) { round_ = visit_of == qi ? m->now - visit : 0; visit = m->now; visit_of = qi; }
        if (m->now + (round_ && round_ <= 4 ? 1 : 2) >= e && s->pc == irq[qi].epc && !s->in_slot && enabled(s)) {
            int64_t d = (int64_t)(m->now - e); if (d) slips++;
            if (d > most) most = d;
            m->now = e; if (!m->irq_pending) system_level(sys);
            // MAME does not run the CPU for less than a clock, and starts the 3D's timer from the clock of the last block
            for (uint32_t k = 1; k < 128 && !m->irq_pending; k++) { m->now += k; machine_ran(m); m->now -= k; if (m->irq_pending) early[k]++; }
            if (!m->irq_pending) { fail("no interrupt due", irq[qi].epc, 0, 0); break; }
            held = false; mips_set_irq(s, CAUSE_IP2, true); system_slice(sys, m->now + 1); continue;
        }
        if (m->now > e + 200) { fprintf(stderr, "%s: frame %u, interrupt %zu: MAME took it at %08X, clock %llu; not there by %llu\n", set, frame, qi, irq[qi].epc, (unsigned long long)e, (unsigned long long)m->now); fail("interrupt", s->pc, irq[qi].epc, 0); break; }
        system_slice(sys, m->now + 1);
    }
    if (s->stop) printf("%s: stopped at %08X: %s\n", set, s->pc, s->stop);
    if (at < nrec && !failed && !s->stop) { size_t left = 0; for (size_t i = at; i < nrec; i++) left += (rec[i].a & 3) != 3; if (left) { printf("%s: %zu records left\n", set, left); failed = true; } }
    printf("%s: %s, %u frames, %.1f s of game: %llu writes and %llu reads in MAME's order, %ld interrupts at its instructions; %.0f s\n", set, failed || s->stop ? "DIFFERS" : "MATCH", frame, m->now / 50e6,
        (unsigned long long)writes, (unsigned long long)reads, taken, (double)(clock() - t0) / CLOCKS_PER_SEC);
    for (int i = 0; i < nother; i++) printf("    %08X: %llu reads, %llu not as here%s%.0u\n", other[i].a, (unsigned long long)other[i].n, (unsigned long long)other[i].bad, other[i].bad ? ", first in frame " : "", other[i].frame);
    printf("    clock set to MAME's at %ld interrupts, by at most %lld; at the read of the level:", slips, (long long)most); for (int i = 0; i < 64; i++) if (late[i]) printf(" %d:%ld", i - 1, late[i]); printf("; interrupts that MAME had earlier, by clocks:"); for (int i = 0; i < 128; i++) if (early[i]) printf(" %d:%ld", i, early[i]); printf("\n");
    printf("    the core's model: %llu vblanks, %llu uploads, %llu line commands; sent %u writes and %u copies of %u words%s%s\n", (unsigned long long)model.frames, (unsigned long long)model.uploads, (unsigned long long)model.lines,
        send_stats.writes, send_stats.copies, send_stats.copied, model.bad ? "; WRONG: " : "", model.what);
    if (ncount) printf("    Count: %zu reads, here at most %lld away\n", ci, (long long)count_off);
    return failed || s->stop || model.bad;
}
