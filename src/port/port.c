// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "port.h"
#include "input.h"
#include "../host/link.h"
#include "../host/send.h"
#include "../machine/games.h"
#include "../mips/dynarec.h"
#include "../sound/thread.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { EARLY = 300000, MB = 1 << 20, QUEUE_US = 20000, MCU_US = 250, MCU_IDLE_US = 4000, MCU_AHEAD_US = 50, SOUND_US = 4000,
    LOOK_US = 500 };                                 // the longest run of the CPU before a look at the core's vblanks
system_t *port_system; const volatile sig_atomic_t *port_stop; static const game_t *game; static const port_roms *roms;
static uint8_t shadow[SHADOW_ALL] __attribute__((aligned(64)));
static int64_t last_vblank, period; static uint16_t vblanks, sent, last;       // sent: VBLANK commands of this session. last: the vblank that the last one waits for

static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static void until(int64_t t) { int64_t n = t - now(); if (n > 0) { struct timespec s = { n / 1000000000, n % 1000000000 }; nanosleep(&s, 0); } }

static void clock_chip(machine_t *m, int t[7]) {
    time_t s = time(0); struct tm c; (void)m;
#ifdef _WIN32
    c = *localtime(&s);
#else
    localtime_r(&s, &c);
#endif
    t[0] = c.tm_sec; t[1] = c.tm_min; t[2] = c.tm_hour; t[3] = c.tm_mday; t[4] = c.tm_mon + 1; t[5] = c.tm_year % 100; t[6] = c.tm_wday;
}
bool port_open(const game_t *g, const port_roms *r) {
    game = g; roms = r; port_system = calloc(1, sizeof *port_system); if (!port_system || !mips_init(&port_system->cpu)) return false;
    mips_t *s = &port_system->cpu; s->ram = dyn_alloc_ram(); s->prg = r->prg; s->bios = r->bios; s->shadow = shadow;
    mips_clocks = dyn_late = true; dyn_init(); memcpy(dyn_idle, game_idle, sizeof game_idle); return s->ram != 0;
}
static void setup(void) {
    uint32_t at = LINK_ROMS, a[4], n[4] = { game->scrtile, game->sprtile, game->textures, game->verts };
    for (int i = 0; i < 4; i++) { n[i] *= MB; a[i] = at; at += n[i]; }
    send_setup(&(send_regions){ a[0], n[0], a[1], n[1], a[2], n[2], a[3], n[3], game->flags });
}
bool port_reset(const uint8_t nvram[0x4000], uint32_t mhz, int sound_cpu, int sound_priority) {
    static uint8_t keep[0x4000]; memcpy(keep, nvram, sizeof keep); system_t *s = port_system; mips_t *c = &s->cpu; thread_stop();
    system_config cfg = { .clock = mhz * 1000000, .sound_div = 2, .mcu_step = MCU_US * mhz, .mcu_idle = MCU_IDLE_US * mhz, .sound_step = SOUND_US * mhz, .samples = roms->samples, .mcu_rom = roms->mcu, .sound_apart = true, .mcu_ahead = MCU_AHEAD_US * mhz };
    memset(c->ram, 0, MIPS_RAM_SIZE); memset(shadow, 0, sizeof shadow); dyn_reset(); system_init(s, &cfg); snd_guns(game->inputs == INPUT_SHOOT);
    s->run = dyn_run; s->m.io_board = (uint8_t)(game->inputs == INPUT_DRIVE ? 2 : game->inputs); s->m.one_rate = true; s->m.wall_clock = clock_chip;
    memcpy(s->m.nvram, keep, sizeof keep); system_reset(s); s->m.nvram_dirty = false;
    if (!thread_start(sound_cpu, sound_priority, QUEUE_US)) return false;
    input_open(); send_open(&s->m); setup(); vblanks = link_vblanks(); sent = 0; last = vblanks; last_vblank = now(); period = 0; return true;
}

// ---- a frame ----
static bool next_vblank(port_times *t) {
    int64_t a = now(); uint16_t v;
    if (period && link_vblanks() == vblanks && last_vblank + period - EARLY > a) until(last_vblank + period - EARLY);
    for (int64_t w = 0; (v = link_vblanks()) == vblanks;) { if (!link_waiting(&w, 1000)) return false; if (!period) usleep(50); }
    int64_t n = now(), d = n - last_vblank; t->vblank += n - a; t->missed += (uint16_t)(v - vblanks - 1);
    bool one = (uint16_t)(v - vblanks) == 1;
    // seen late: counted from where it should have been
    if (one && d > 15500000 && d < 17000000 && (!period || (d > period - 200000 && d < period + 200000))) period = period ? period + (d - period) / 16 : d;
    last_vblank = !one || !period || d > period + 200000 || d < period - 200000 ? n : last_vblank + period + (d - period) / 4;
    vblanks = v; return true;
}
// The game's frame after vblank N is the core's picture after N + depth, so that a frame may take up to that vblank, and depth VBLANKs always wait in the ring. Where it is more, or the game
// is more than one 3D picture ahead, the game waits. A vblank for which the core has no picture gets the last one again. A frame that is ready only during that is not shown: its VBLANK is
// the next one, and the next frame's picture comes there, so the game does not lose time by it
static uint16_t waiting(void) { return (uint16_t)(sent - (uint16_t)link_status()); }
static bool behind(void) { uint64_t s = link_status(); return waiting() > game->depth || (uint16_t)((uint16_t)(s >> 16) - (uint16_t)(s >> 32)) > 1; }
bool port_frame(port_times *t) {
    system_t *s = port_system; machine_t *m = &s->m; memset(t, 0, sizeof *t);
    if (!next_vblank(t)) return false;
    int left = (int16_t)(last - vblanks); if (left < 0) left = 0;
    int64_t n = 0; while ((waiting() > left || behind()) && now() < last_vblank + 300000) if (!link_waiting(&n, 1000)) return false;                // its answer to this vblank
    t->answer = now() - last_vblank;
    for (int64_t a = now(); behind(); t->waited = now() - a) { port_times w = { 0 }; if ((port_stop && *port_stop) || !next_vblank(&w)) return false;
        for (n = 0; behind() && now() < last_vblank + 300000;) if (!link_waiting(&n, 1000)) return false; }
    input_poll(game->inputs, s->io.in, s->io.analog);
    uint16_t w = waiting(); if (input_paused()) { if (!w) send_again(vblanks); return true; }
    if ((int16_t)(vblanks + w - last) > 0) last = (uint16_t)(vblanks + w);  // the core takes one VBLANK at a vblank: one that came late moves all behind it
    for (; w < game->depth && (int16_t)(vblanks + game->depth - last) > 0; w++, sent++, t->again++) { send_again(last); send_gate(++last); }
    int64_t a = now(); uint32_t v = m->vblanks; uint16_t seen = vblanks, x; bool again = false;
    while (system_slice(s, m->now + s->cfg.clock / 1000000 * LOOK_US), m->vblanks == v && !s->cpu.stop)
        if ((x = link_vblanks()) != seen) { seen = x; if ((int16_t)(x - last) >= 0) { send_again(x); again = true; t->again++; } }
    x = link_vblanks(); t->unseen = again && x == seen; if ((int16_t)(x - last) > 0) last = x;
    send_picture(++last, !t->unseen);
    sent++; thread_time((int64_t)(m->now * 32 / (s->cfg.clock / 1000000)));
    t->cpu = now() - a; return !s->cpu.stop && !link_lost();
}
