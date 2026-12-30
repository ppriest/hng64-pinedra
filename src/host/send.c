// SPDX-License-Identifier: GPL-3.0-or-later
#include "send.h"
#include "link.h"
#include "../mips/dynarec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

// The machine's callbacks are reached from recompiled code, which has the game's values in the FPU's registers: they are saved round what may use NEON
#ifdef __arm__
#define PLAIN __attribute__((target("general-regs-only")))
PLAIN __attribute__((noinline)) static void aside(void (*f)(void)) {
    register void (*g)(void) __asm__("r4") = f;
    __asm__ volatile("vpush {d0-d7}\n vpush {d16-d31}\n blx r4\n vpop {d16-d31}\n vpop {d0-d7}" :: "r"(g) : "r0", "r1", "r2", "r3", "ip", "lr", "cc", "memory");
}
#else
#define PLAIN
static void aside(void (*f)(void)) { f(); }
#endif

enum { TARGETS = VT_NONE, CHUNK = LINK_DATA_SIZE / 8, MERGE = 2 };
static const uint32_t WORDS[TARGETS] = { 0x3000, 5, 14, 0x1000, 24, 0x20000, 0x80, 12 };
enum { ON_LINES = 1 << VT_SPRITE_REG | 1 << VT_VIDEO_REG | 1 << VT_PALETTE | 1 << VT_TCRAM | 1 << VT_TILE, OF_3D = 1 << VT_DLIST | 1 << VT_3D_CTRL };

send_stats_t send_stats;
static machine_t *m; static const uint8_t *memory[TARGETS];
static uint32_t bits[TARGETS][0x20000 / 32], groups[TARGETS][0x20000 / 1024];      // words that changed; groups: words of bits that are not 0
static uint32_t changed;                    // targets with any
static int split = -1;                      // the picture's line at which the video registers last changed; -1: not yet
static uint32_t data, part, fences[8];

// A picture is recorded and goes to the core whole. The one before it is kept: while the core has no new picture, its splits have to be sent again for every vblank, and before them
// what the memories held at its top. mirror: what the core has after all that was recorded
enum { NOTHING = ~0u };
typedef struct { uint8_t kind, t; uint32_t from, n, at, old; } op_t;     // kind: WORDS, SPLIT (from: the line), UPLOAD (from: the value). at, old: in the words; old: before it, for 2D behind a split
enum { WORDS_OP, SPLIT, UPLOAD };
typedef struct { op_t *op; uint32_t *w, ops, room, n, size, splits; bool ends; } picture_t;
static picture_t pictures[2], *next = &pictures[0], *shown = &pictures[1];
static uint32_t *mirror[TARGETS]; static bool any_shown, again;

static uint32_t value(int t, uint32_t i) { uint32_t v; memcpy(&v, memory[t] + i * 4, 4); return t == VT_TILE && m->cpu->shadow ? v : __builtin_bswap32(v); }
PLAIN static inline void mark(int t, uint32_t i) { bits[t][i >> 5] |= 1u << (i & 31); groups[t][i >> 10] |= 1u << (i >> 5 & 31); changed |= 1u << t; }

// The data area is a ring of eight parts: going into one waits until the core has read what was there
static uint32_t *room(uint32_t words, uint32_t *at) {
    if (data + words * 4 > (part + 1) * CHUNK) {
        fences[part] = link_fence(); part = (part + 1) % 8; data = part * CHUNK;
        if (fences[part] && !link_done(fences[part])) { send_stats.waits++; link_send(); link_wait(fences[part], 1000); }
    }
    *at = LINK_DATA + data; data += (words + 1) / 2 * 8; return link_store(*at);        // the core reads from 8-aligned addresses only
}
static void *grown(void *p, uint32_t *room, uint32_t need, size_t size) {
    if (need <= *room) return p;
    while (*room < need) *room = *room ? *room * 2 : 4096;
    if (!(p = realloc(p, *room * size))) { fprintf(stderr, "send: no memory\n"); abort(); } return p;
}
static op_t *add(int kind, int t, uint32_t from, uint32_t n) {
    picture_t *p = next; p->op = grown(p->op, &p->room, p->ops + 1, sizeof *p->op); p->w = grown(p->w, &p->size, p->n + 2 * n, 4);
    op_t *o = &p->op[p->ops++]; *o = (op_t){ (uint8_t)kind, (uint8_t)t, from, n, p->n, NOTHING }; p->n += n; return o;
}
static void words(int t, uint32_t from, uint32_t n) {
    op_t *o = add(WORDS_OP, t, from, n); uint32_t *d = next->w + o->at;
    if (t == VT_TILE && m->cpu->shadow) memcpy(d, memory[t] + from * 4, n * 4); else {
        uint32_t i = 0;
#ifdef __ARM_NEON
        for (const uint8_t *p = memory[t] + from * 4; i + 4 <= n; i += 4) vst1q_u8((uint8_t *)(d + i), vrev32q_u8(vld1q_u8(p + i * 4)));
#endif
        for (; i < n; i++) d[i] = value(t, from + i);
    }
    if (!(ON_LINES >> t & 1)) return;
    if (next->splits) { o->old = next->n; next->n += n; memcpy(next->w + o->old, mirror[t] + from, n * 4); }
    memcpy(mirror[t] + from, d, n * 4);
}
static void target(int t) {
    uint32_t from = 0, end = 0;             // a run of words; a gap of words that did not change is cheaper sent than skipped
    for (uint32_t g = 0; g < (WORDS[t] + 1023) / 1024; g++) for (uint32_t b = groups[t][g]; b; b &= b - 1) {
        uint32_t k = g * 32 + (uint32_t)__builtin_ctz(b), v = bits[t][k]; bits[t][k] = 0;
        while (v) {
            uint32_t s = (uint32_t)__builtin_ctz(v), n = ~(v >> s) ? (uint32_t)__builtin_ctz(~(v >> s)) : 32, i = k * 32 + s;
            if (end && (i > end + MERGE || end - from + n > 0x4000)) { words(t, from, end - from); from = i; } else if (!end) from = i;
            end = i + n; v = s + n > 31 ? 0 : v & ~0u << (s + n);
        }
    }
    if (end) words(t, from, end - from);
    memset(groups[t], 0, sizeof groups[t]); changed &= ~(1u << t);
}
static void targets(uint32_t set) { for (uint32_t s = changed & set; s; s &= s - 1) target(__builtin_ctz(s)); }

static void tiles(void) {                   // what the recompiled code wrote by itself
    mips_t *s = m->cpu; if (!s->shadow) return;
    for (uint32_t p = 0; p < SHADOW_SIZE >> 17; p++) for (uint32_t b = s->tile_pages[p]; b; b &= b - 1) {
        uint32_t page = p * 32 + (uint32_t)__builtin_ctz(b); uint8_t *d = s->shadow + SHADOW_SIZE + page * 64;
        for (uint32_t i = 0; i < 64; i++) if (d[i]) { uint32_t w = (page * 64 + i) * 16; bits[VT_TILE][w >> 5] |= 0xffffu << (w & 31); groups[VT_TILE][w >> 10] |= 1u << (w >> 5 & 31); d[i] = 0; }
        changed |= 1u << VT_TILE;
    }
    memset(s->tile_pages, 0, sizeof s->tile_pages); dyn_tiles_taken(s);
}

// MAME draws a picture at its vblank with the memory as it is then. A video register that changes splits it: the lines above are drawn at that moment. So all other writes count
// from the split before them, or from the picture's top, and only a split needs its line
static void split_here(void) { tiles(); targets(ON_LINES); add(SPLIT, 0, (uint32_t)split - 1, 0); next->splits++; }
PLAIN static int beam(void) { uint32_t l = machine_line(m); return l < m->first_blank ? (int)l : -1; }
PLAIN static bool changes(uint32_t i, uint32_t v, uint32_t mask) {
    uint32_t old; __builtin_memcpy(&old, memory[VT_VIDEO_REG] + i * 4, 4); old = __builtin_bswap32(old); if (!((old ^ v) & mask)) return false;
    int now = beam(); if (now > 0 && now != split) { split = now; aside(split_here); } return true;
}

static uint32_t queued;
static void upload(void) { targets(OF_3D); add(UPLOAD, 0, queued, 0); }
static void window(void) { target(VT_TCRAM); }
PLAIN static void video(machine_t *x, vtarget_t t, uint32_t offset, uint32_t v, uint32_t mask) {
    (void)x;
    if (t == VT_VIDEO_REG && offset < WORDS[t] * 4 && !changes(offset >> 2, v, mask)) return;
    if (offset < WORDS[t] * 4) mark(t, offset >> 2);
    if (t == VT_DLIST && offset == 0x200) { queued = v; aside(upload); }
}
// The core takes the picture's window at the write of its size, as the game's own order has it
PLAIN static void resized(machine_t *x) { (void)x; aside(window); }
static bool ends;
static void picture(void) { tiles(); targets(~0u); split = -1; next->ends = ends; send_stats.vblanks++; }
PLAIN static void vblank(machine_t *x, bool swap) { (void)x; ends = swap; aside(picture); }

// ---- to the core
static void words_out(int t, uint32_t from, uint32_t n, const uint32_t *w) {
    send_stats.commands++;
    if (n < 3) { for (uint32_t i = 0; i < n; i++) link_write(t, 15, (from + i) * 4, w[i]); send_stats.writes += n; return; }
    uint32_t at; memcpy(room(n, &at), w, n * 4); link_copy(t, from * 4, at, n); send_stats.copies++; send_stats.copied += n;
}
enum { ON_SCREEN = 1, OFF_SCREEN = 2, SPLITS = 4 };
static void out(const picture_t *p, uint32_t from, int what, uint16_t frame) {
    for (uint32_t i = from; i < p->ops; i++) {
        const op_t *o = &p->op[i];
        if (o->kind == SPLIT) { if (what & SPLITS) { link_line(frame, o->from); send_stats.lines++; } }
        else if (o->kind == UPLOAD) { if (what & OFF_SCREEN) { link_write(VT_DLIST, 15, 0x200, o->from); send_stats.uploads++; } }
        else if (what & (ON_LINES >> o->t & 1 ? ON_SCREEN : OFF_SCREEN)) words_out(o->t, o->from, o->n, p->w + o->at);
    }
}
void send_picture(uint16_t vblank, bool in_time) {
    picture_t *p = next; if (again) link_mark(LINK_NEW);
    if (in_time) { out(p, 0, ON_SCREEN | OFF_SCREEN | SPLITS, (uint16_t)(vblank - 1)); link_vblank(vblank, p->ends); }
    else { out(p, 0, OFF_SCREEN, 0); link_vblank(vblank, p->ends | LINK_LATE); out(p, 0, ON_SCREEN, 0); }       // its 2D waits for the vblank, and the next picture's comes on top
    link_send(); next = shown; shown = p; next->ops = next->n = next->splits = 0; any_shown = true; again = false;
}
void send_again(uint16_t frame) {
    const picture_t *p = shown; uint32_t first = 0; if (!any_shown) return;
    link_mark(LINK_AGAIN); again = true; send_stats.again++;
    if (p->splits) {
        while (p->op[first].kind != SPLIT) first++;
        for (uint32_t i = p->ops; i-- > first;) if (p->op[i].old != NOTHING) words_out(p->op[i].t, p->op[i].from, p->op[i].n, p->w + p->op[i].old);
        out(p, first, ON_SCREEN | SPLITS, frame);
    }
    link_send();
}
void send_gate(uint16_t vblank) { link_vblank(vblank, LINK_GATE); link_send(); again = false; }

static void everything(void) { for (int t = 0; t < TARGETS; t++) for (uint32_t i = 0; i < WORDS[t]; i++) mark(t, i); }
void send_open(machine_t *machine) {
    m = machine; m->video = video; m->vblank = vblank; m->resized = resized; memset(fences, 0, sizeof fences); data = part = 0; split = -1; any_shown = again = false;
    for (int i = 0; i < 2; i++) pictures[i].ops = pictures[i].n = pictures[i].splits = 0;
    for (int t = 0; t < TARGETS; t++) if (!mirror[t] && ON_LINES >> t & 1 && !(mirror[t] = calloc(WORDS[t], 4))) { fprintf(stderr, "send: no memory\n"); abort(); }
    const uint8_t *p[TARGETS] = { m->sprite, m->sprite_reg, m->video_reg, m->palette, m->tcram, m->cpu->shadow ? m->cpu->shadow : m->tile, m->dlist, m->ctrl3d }; memcpy(memory, p, sizeof p);
    memset(bits, 0, sizeof bits); memset(groups, 0, sizeof groups); changed = 0;
}
void send_setup(const send_regions *r) {
    const uint32_t v[9] = { r->scrtile, r->scrtile_size, r->sprtile, r->sprtile_size, r->textures, r->textures_size, r->verts, r->verts_size, r->flags };
    for (uint32_t i = 0; i < 9; i++) link_write(LINK_SETUP, 15, i * 4, v[i]);
    link_write(LINK_SETUP, 15, 0x3c, 1); everything(); targets(~0u); out(next, 0, ON_SCREEN | OFF_SCREEN, 0); next->ops = next->n = 0; link_send();
}
