// SPDX-License-Identifier: GPL-3.0-or-later
// free_run <set> [frames] [clock MHz] [sound step, us] [MCU step, us] [what MAME waits after a sound command, us]
// The whole CPU side as the port runs it, by itself: only the inputs come from MAME's record, at their times. What the ring brings the model of the core has
// to be what the game wrote. How far it gets is counted beside MAME: uploads, sound commands and 2D writes in every tenth of the run.
#include "../src/machine/system.h"
#include "../src/mips/dynarec.h"
#include "../src/machine/games.h"
#include "../src/host/link.h"
#include "../src/host/send.h"
#include "core_model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int64_t t; uint8_t kind, n, v; } input_t;
enum { PARTS = 10, UPLOADS = 0, COMMANDS, KINDS };
static const char *set; static system_t *sys; static input_t *input; static size_t ninput, ii; static uint32_t frames, frame, tiles_bad, first_bad; static uint64_t mame[KINDS][PARTS + 1], here[KINDS][PARTS + 1];
static uint8_t shadow[SHADOW_ALL] __attribute__((aligned(64)));
static void *load(const char *dir, const char *name, size_t *size) {
    char p[600]; snprintf(p, sizeof p, "work/%s-%s/%s", dir, set, name); FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
#ifdef _WIN32
    _fseeki64(f, 0, SEEK_END); size_t n = (size_t)_ftelli64(f);
#else
    fseeko(f, 0, SEEK_END); size_t n = (size_t)ftello(f);
#endif
    rewind(f); void *b = malloc(n + 4); if (!b || fread(b, 1, n, f) != n) { fprintf(stderr, "%s: short\n", p); exit(1); }
    fclose(f); if (size) *size = n; return b;
}
static uint8_t *words(uint8_t *p, uint32_t n) { for (uint32_t i = 0; i < n; i += 4) { uint32_t v; memcpy(&v, p + i, 4); v = __builtin_bswap32(v); memcpy(p + i, &v, 4); } return p; }
static void count(uint64_t k[KINDS][PARTS + 1], uint32_t f, uint32_t a, uint32_t v) {
    uint32_t i = f * PARTS / frames; if (i > PARTS) i = PARTS;
    k[UPLOADS][i] += a == 0x20300200; k[COMMANDS][i] += a == 0x68000008 && v >> 16 & 1;
}
static void io_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) {
    uint32_t l = machine_line(s->host); count(here, frame, a, v); model_write(a, v, mask, l, l < sys->m.first_blank); machine_write(s->host, a, v, mask);
}
static void (*send_vblank)(machine_t *, bool); static uint16_t sent;
static void vblank(machine_t *m, bool swap) {
    model_vblank(swap); send_vblank(m, swap); send_picture(++sent, true); model_all(); frame++;
    if (sys->cpu.shadow && memcmp(model_tiles(), sys->cpu.shadow, SHADOW_SIZE) && !tiles_bad++) first_bad = frame;
}
static void inputs(void *host, uint64_t to) {
    (void)host; int64_t t = (int64_t)(to * 8 / (sys->cfg.clock / 1000000));
    for (; ii < ninput && input[ii].t <= t; ii++) { iomcu_run(input[ii].t); if (input[ii].kind == 1) sys->io.in[input[ii].n] = input[ii].v; else sys->io.analog[input[ii].n & 7] = input[ii].v; }
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    set = argv[1]; frames = argc > 2 ? (uint32_t)atoi(argv[2]) : 5400; uint32_t mhz = argc > 3 ? (uint32_t)atoi(argv[3]) : 100, sound = argc > 4 ? (uint32_t)atoi(argv[4]) : 4000, mcu = argc > 5 ? (uint32_t)atoi(argv[5]) : 250, wait = argc > 6 ? (uint32_t)atoi(argv[6]) : 0;
    size_t n; uint32_t (*r)[3] = load("ref", "ref.bin", &n), f = 0; n /= 12; input = malloc(sizeof *input * 100000);
    for (size_t i = 0; i < n && f < frames; i++) {
        uint32_t a = r[i][0], k = a >> 2 & 63;
        if ((a & 3) == 3 && k) input[ninput++] = (input_t){ r[i][1] ? ((int64_t)r[i][1] + r[i][2]) / 2 : 0, (uint8_t)k, (uint8_t)(a >> 8), (uint8_t)(a >> 16) }; else if ((a & 0xff) == 3) f = a >> 8; else if ((a & 3) == 1) count(mame, f, a & ~3u, r[i][1]);
    }
    free(r);
    // The record holds a coin for one frame, which a game that polls at another moment misses: here no input changes again within 100 ms
    int64_t held[2][256] = { 0 }; for (size_t i = 0; i < ninput; i++) if (input[i].t) { int64_t *h = &held[input[i].kind & 1][input[i].n]; if (*h && input[i].t < *h + 800000) input[i].t = *h + 800000; *h = input[i].t; }
    for (size_t i = 1; i < ninput; i++) { input_t x = input[i]; size_t j = i; for (; j && input[j - 1].t > x.t; j--) input[j] = input[j - 1]; input[j] = x; }
    sys = calloc(1, sizeof *sys); if (!mips_init(&sys->cpu)) return 1;
    mips_t *s = &sys->cpu; machine_t *m = &sys->m; s->ram = dyn_alloc_ram(); s->prg = words(load("roms", "prg.bin", 0), MIPS_PRG_SIZE); s->bios = words(load("roms", "bios.bin", 0), MIPS_BIOS_SIZE);
    system_config c = { .clock = mhz * 1000000, .sound_div = 2, .mcu_step = mcu * mhz, .mcu_idle = (mcu < 4000 ? 4000 : mcu) * mhz, .sound_step = sound * mhz, .command_wait = wait * mhz,
        .samples = load("snd", "samples.bin", 0), .mcu_rom = load("ref", "iomcu.bin", 0), .mcu_ahead = 50 * mhz };
    mips_clocks = dyn_late = true; dyn_init(); memcpy(dyn_idle, game_idle, sizeof game_idle); s->shadow = shadow; dyn_reset(); system_init(sys, &c); if (getenv("NOSKIP")) s->skip_reads = 0, s->same_reads = 0; dyn_idle_check = getenv("IDLECHECK");
    m->io_board = !strcmp(set, "roadedge") || !strcmp(set, "xrally") ? 2 : !strcmp(set, "bbust2") ? 3 : 1; sys->run = dyn_run; sys->before_mcu = inputs;
    memcpy(m->nvram, load("ref", "nvram.bin", 0), sizeof m->nvram); system_reset(sys);
    if (!link_attach(model_open(), 0x40000, model_step)) return 1;
    model_load(VT_VIDEO_REG, m->video_reg); model_load(VT_3D_CTRL, m->ctrl3d); model_skip_tiles();
    send_open(m); send_setup(&(send_regions){ 0 }); send_vblank = m->vblank; m->vblank = vblank; s->io_write = io_write;
    while (frame < frames && !s->stop) system_slice(sys, ~0ull);
    if (s->stop) printf("%s: stopped at %08X: %s\n", set, s->pc, s->stop);
    bool bad = s->stop || model.bad || tiles_bad;
    printf("%s: %s, %u frames at %u MHz, %.1f s of game, sound in steps of %u us, the MCU of %u; %u writes, %u copies of %u words, %llu lines%s%s", set, bad ? "WRONG" : "ok", frame, mhz, (double)m->now / m->clock, sound, mcu,
        send_stats.writes, send_stats.copies, send_stats.copied, (unsigned long long)model.lines, model.bad ? "; " : "", model.what);
    if (tiles_bad) printf("; tile memory differs at %u vblanks, first %u", tiles_bad, first_bad);
    for (int k = 0; k < KINDS; k++) { printf("\n    %-15s MAME ", k ? "sound commands" : "uploads"); for (int i = 0; i < PARTS; i++) printf(" %5llu", (unsigned long long)mame[k][i]); printf("\n    %-15s here ", ""); for (int i = 0; i < PARTS; i++) printf(" %5llu", (unsigned long long)here[k][i]); }
    printf("\n    %u waits left out, %u instructions interpreted of %u M clocks\n", dyn_stats.idles, dyn_stats.interpreted, (unsigned)(m->now / 1000000)); return bad;
}
