// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "core_model.h"
#include "../src/host/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SPRITE, SPRITE_REG, VIDEO_REG, PALETTE, TCRAM, TILE, DLIST, CTRL, TARGETS, LINES = 448, KEEP = 64, UPS = 4096 };
static const struct { uint32_t base, words; } MAP[TARGETS] = { { 0x20000000, 0x3000 }, { 0x20010000, 5 }, { 0x20190000, 14 }, { 0x20200000, 0x1000 }, { 0x20208000, 24 }, { 0x20100000, 0x20000 }, { 0x20300000, 0x80 }, { 0x30000000, 12 } };
typedef struct { uint32_t *w[TARGETS]; uint64_t h[TARGETS]; } state;
typedef struct { uint64_t line[LINES], sprite, ctrl; bool swap; } shown;
model_result model;
static state game, core; static shown want[KEEP], have; static uint64_t ups[UPS], made, taken_ups; static uint64_t gframe, cframe; static uint32_t gline, cline;
static uint8_t *window; static uint32_t epoch, head, seed = 7; static bool go;

static uint64_t mix(uint64_t t, uint64_t i, uint64_t v) { uint64_t x = (t << 56 ^ i << 32 ^ v) + 0x9e3779b97f4a7c15u; x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9u; x = (x ^ x >> 27) * 0x94d049bb133111ebu; return x ^ x >> 31; }
static void put(state *s, unsigned t, uint32_t i, uint32_t v, uint32_t mask) {
    uint32_t *p = &s->w[t][i], n = (*p & ~mask) | (v & mask); if (n == *p) return;
    s->h[t] ^= mix(t, i, *p) ^ mix(t, i, n); *p = n;
}
static bool no_tiles; void model_skip_tiles(void) { no_tiles = true; } const uint32_t *model_tiles(void) { return core.w[TILE]; }
static uint64_t flat(const state *s) { return (no_tiles ? 0 : s->h[TILE]) ^ s->h[SPRITE_REG] ^ s->h[VIDEO_REG] ^ s->h[PALETTE] ^ s->h[TCRAM]; }
static uint32_t *at(uint32_t a) { return (uint32_t *)(void *)(window + (a & 0xfffffff)); }
static uint32_t rnd(void) { return seed = seed * 1664525 + 1013904223; }
uint32_t model_setup[16]; static bool alone, timed; static uint16_t done, last_number, arrived, taken; static bool waits; void model_alone(void) { alone = true; } void model_timed(void) { timed = true; } const uint32_t *model_memory(int t) { return core.w[t]; }
static void bad(const char *what, uint64_t n) { if (!model.bad++) snprintf(model.what, sizeof model.what, "%s, at vblank %llu, number %llu", what, (unsigned long long)cframe, (unsigned long long)n); }

uint8_t *model_open(void) {
    window = calloc(1, LINK_DATA + LINK_DATA_SIZE - LINK_BASE);
    for (int i = 0; i < 2; i++) for (int t = 0; t < TARGETS; t++) (i ? &core : &game)->w[t] = calloc(MAP[t].words, 4);
    at(LINK_CTRL)[0x10 / 4] = at(LINK_CTRL)[0xc4 / 4] = LINK_TAG; at(LINK_CTRL)[0x14 / 4] = 1; return window;
}
void model_load(int t, const uint8_t *p) { for (uint32_t i = 0; i < MAP[t].words; i++, p += 4) put(&game, (unsigned)t, i, (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3], ~0u); }

// ---- the game's writes
void model_write(uint32_t a, uint32_t v, uint32_t mask, uint32_t line, bool on_screen) {
    if (a - 0x2000d800 < 0xc00 || a - 0x2000e400 < 0xc00) {     // MAME: spriteram clears, words 0, 2, 4 and 6 of two sprites, or 1, 5 and 7
        bool odd = a >= 0x2000e400; uint32_t s = (a - (odd ? 0x2000e400 : 0x2000d800)) / 4 * 16;
        for (uint32_t k = 0; k < 2; k++) {
            if (!(mask & (k ? odd ? 0x0000ffffu : 0x0000ff00u : 0xffff0000u))) continue;
            for (uint32_t w = 0; w < 8; w++) if (odd ? w == 1 || w == 5 || w == 7 : !(w & 1)) put(&game, SPRITE, s + k * 8 + w, 0, ~0u);
        }
        return;
    }
    if (a == 0x20300200) { if (made - taken_ups < UPS) ups[made % UPS] = game.h[DLIST] ^ game.h[CTRL]; else bad("too many uploads wait", made); made++; return; }
    for (unsigned t = 0; t < TARGETS; t++) if (a - MAP[t].base < MAP[t].words * 4) {
        // MAME draws the lines above only when a video register changes
        uint32_t i = (a - MAP[t].base) / 4; if (on_screen && t == VIDEO_REG && (game.w[t][i] ^ v) & mask) for (; gline < line && gline < LINES; gline++) want[gframe % KEEP].line[gline] = flat(&game);
        put(&game, t, (a - MAP[t].base) / 4, v, mask); return;
    }
}
void model_vblank(bool swap) {
    shown *w = &want[gframe % KEEP]; for (; gline < LINES; gline++) w->line[gline] = flat(&game);
    w->sprite = game.h[SPRITE]; w->ctrl = game.h[CTRL]; w->swap = swap; gline = 0; gframe++; if (gframe - cframe >= KEEP) bad("vblanks that the core did not get", gframe);
}

// ---- the core
static bool repeated;                       // the last picture is being shown again: its lines have to be what they were
static void repeat_ends(void) {
    if (repeated && cframe) { const shown *w = &want[(cframe - 1) % KEEP]; for (; cline < LINES; cline++) have.line[cline] = flat(&core);
        for (uint32_t l = 0; l < LINES; l++) if (have.line[l] != w->line[l]) { bad("a picture shown again differs from line", l); break; }
        model.again++; }
    repeated = false; cline = 0;
}
static void core_vblank(bool swap, uint16_t frame, bool late) {
    if (cframe >= gframe) { bad("a vblank too early", cframe); return; }
    if (timed ? (int16_t)(frame - last_number) <= 0 && cframe : frame != (uint16_t)(cframe + 1)) bad("the vblank's number is not", cframe + 1);
    const shown *w = &want[cframe % KEEP]; for (; cline < LINES; cline++) have.line[cline] = flat(&core);
    if (!late) for (uint32_t l = 0; l < LINES; l++) if (have.line[l] != w->line[l]) { bad("2D differs from line", l); break; }
    if (core.h[SPRITE] != w->sprite) bad("the sprite list differs", 0);
    if (core.h[CTRL] != w->ctrl) bad("the 3D registers differ", 0);
    if (swap != w->swap) bad("the end of the 3D picture differs", 0);
    cline = 0; cframe++; model.frames++;
}
void model_status(void) { uint32_t *c = at(LINK_CTRL) + 0x8000 / 4; c[0] = (uint32_t)done << 16 | done; c[1] = (uint32_t)(taken_ups & 0xffff) << 16 | done; }
static void run(int k) {
    uint32_t *c = at(LINK_CTRL), tail = c[0x30 / 4], n = c[0x24 / 4], end = tail & 0xfffff;
    if (tail >> 20 != epoch) { epoch = tail >> 20; head = 0; waits = false; go = false; done = 0; model_status(); c[0x38 / 4] = 0; c[0x3c / 4] = epoch; memset(model_setup, 0, sizeof model_setup); return; }
    for (; k && head != end; k--) {
        uint32_t *w = at(c[0x20 / 4]) + head, op = w[0] >> 24, len = op == 0 ? 1 : op == 5 || op == 0x81 ? 3 : op == 0x80 ? 4 : op == 0x83 || op == 0x84 ? 2 : 0;
        if (!len || head + len > n || ((end - head) & (n - 1)) < len) { printf("model: bad command %08x at %u of %u\n", w[0], head, n); exit(1); }
        if (op == 0x84 && (alone || timed)) {           // taken at a vblank, one at each: not at the one during which it came
            uint16_t count = (uint16_t)at(LINK_CTRL)[0x2008 / 4]; if (!waits) { waits = true; arrived = count; }
            if (count == arrived || (int16_t)((uint16_t)w[1] - count) > 0) break;
            waits = false; taken = count;
        }
        if (op) model.commands++;
        else if (w[0]) { repeat_ends(); repeated = w[0] == LINK_AGAIN && !alone; }
        if (op >= 0x80 && !go && !(op == 0x81 && (w[0] >> 20 & 15) == LINK_SETUP)) bad("a command before the set-up", op);
        if (op == 5) *at(w[1]) = w[2];
        if (op == 0x80 && w[2] & 7) bad("a copy from an address that is not 8-aligned", w[2]);
        if (op == 0x80) {
            uint32_t t = w[0] >> 16 & 0xff; if (t >= TARGETS || w[1] / 4 + w[3] > MAP[t].words || w[2] - LINK_DATA > LINK_DATA_SIZE - w[3] * 4) { printf("model: bad copy %08x %08x %08x %08x\n", w[0], w[1], w[2], w[3]); exit(1); }
            for (uint32_t i = 0; i < w[3]; i++) { put(&core, t, w[1] / 4 + i, at(w[2])[i], ~0u); at(w[2])[i] = 0xbad0bad0; }
        }
        if (op == 0x81) {
            uint32_t t = w[0] >> 20 & 15, m = 0; for (int b = 0; b < 4; b++) if (w[0] >> (16 + b) & 1) m |= 0xffu << 8 * b;
            if (t == LINK_SETUP) { model_setup[w[1] / 4 & 15] = w[2]; if (w[1] == 0x3c && w[2] & 1) go = true; }
            else if (t == DLIST && w[1] == 0x200) {
                if (alone) {} else if (taken_ups >= made) bad("an upload too early", made); else if (ups[taken_ups % UPS] != (core.h[DLIST] ^ core.h[CTRL])) bad("an upload differs", taken_ups);
                taken_ups++; model.uploads++;
            } else if (t >= TARGETS || w[1] / 4 >= MAP[t].words) bad("a write outside", w[0]); else put(&core, t, w[1] / 4, w[2], m);
        }
        if (op == 0x83) {
            uint32_t l = w[1] & 0x1ff; if (alone) {} else if (timed ? (int16_t)((w[1] >> 16) - at(LINK_CTRL)[0x2008 / 4]) > 0 || (cframe && (int16_t)((w[1] >> 16) - last_number) < 0) : w[1] >> 16 != (uint16_t)cframe) bad("a line of another picture", w[1] >> 16);
            for (; cline <= l && cline < LINES; cline++) have.line[cline] = flat(&core);
            model.lines++; if (timed && cframe && (int16_t)((w[1] >> 16) - taken) < 0) model.late++;
        }
        if (op == 0x84 && (w[0] >> 17 & 1)) { repeat_ends(); model.gates++; }
        else if (op == 0x84 && alone) model.frames++;
        else if (op == 0x84) { bool l = w[0] >> 18 & 1; if (l) { repeat_ends(); model.unseen++; } core_vblank(w[0] >> 16 & 1, (uint16_t)w[1], l); }
        if (op == 0x84) { done++; last_number = (uint16_t)w[1]; model_status(); }
        head += len; if (head == n) head = 0;
    }
    c[0x38 / 4] = head;
}
void model_step(void) { run((int)(rnd() >> 24) % 40); }
void model_all(void) { uint32_t *c = at(LINK_CTRL); do run(1 << 30); while (head != (c[0x30 / 4] & 0xfffff)); }
