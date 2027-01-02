// SPDX-License-Identifier: GPL-3.0-or-later
// The recompiler against the interpreter:
//   check_dyn <window> <roms> [chunk]    a replayed window, all registers compared every chunk instructions, RAM at the end
//   check_dyn fuzz <cases> [seed]        blocks of random instructions on random registers
#include "replay.h"
#include "../src/mips/dynarec.h"
#include "../src/machine/games.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int differ(const mips_t *a, const mips_t *b, bool print) {       // a interpreter, b recompiler
    int n = 0;
#define F(name, x, y) if ((x) != (y)) { n++; if (print) fprintf(stderr, "  %-6s interpreter %016llX, recompiler %016llX\n", name, (unsigned long long)(x), (unsigned long long)(y)); }
    char t[8];
    for (int i = 0; i < 32; i++) {
        snprintf(t, sizeof t, "R%d", i); F(t, a->r[i], b->r[i]) snprintf(t, sizeof t, "F%d", i); F(t, a->f[i], b->f[i])
        snprintf(t, sizeof t, "CP0 %d", i); F(t, a->cp0[i], b->cp0[i])
    }
    F("PC", a->pc, b->pc) F("HI", a->hi, b->hi) F("LO", a->lo, b->lo) F("FCR31", a->fcr31, b->fcr31) F("LLBIT", a->llbit, b->llbit)
    F("SLOT", (uint32_t)a->in_slot, (uint32_t)b->in_slot) if (a->in_slot) F("TARGET", a->target, b->target)
    return n;
}
static void feed(replay_t *r, uint32_t i) {             // the value MAME's MFC0 had
    uint32_t v = r->fed[r->fed_at++]; r->cpu.r[i >> 16 & 31] = (uint64_t)(int32_t)v; if ((i >> 11 & 31) == CP0_CAUSE) r->cpu.cp0[CP0_CAUSE] = v;
}

static void run_all(mips_t *s, int32_t n) { while (n > 0) { dyn_run(s, n); int32_t k = mips_ran(s); if (k <= 0) break; n -= k; } }   // the board ends a run when something comes due

static int window(const char *win, const char *roms, uint32_t chunk) {
    static replay_t a, b;
    uint8_t *ram = dyn_alloc_ram(); dyn_init(); memcpy(dyn_idle, game_idle, sizeof game_idle);
    replay_open(&a, win, roms); replay_open(&b, win, roms); memcpy(ram, b.cpu.ram, MIPS_RAM_SIZE); free(b.cpu.ram); b.cpu.ram = ram;
    if (!replay_load_events(&a, win) || !replay_load_events(&b, win)) { fprintf(stderr, "no events.bin: run check_interp first\n"); return 1; }
    mips_t *s = &a.cpu;
    for (uint32_t at = 0; at < a.insns;) {
        if (a.irq_at < a.nirq && a.irq[a.irq_at] == at) { a.irq_at++; mips_set_irq(s, CAUSE_IP2, true); mips_take_irq(s); mips_set_irq(&b.cpu, CAUSE_IP2, true); mips_take_irq(&b.cpu); }
        uint32_t stop = a.irq_at < a.nirq ? a.irq[a.irq_at] : a.insns, from = s->pc, n = 0, fed = 0;
        mips_set_fcr31(s, s->fcr31);
        while (n < chunk && at + n < stop && !fed && !s->stop) { uint32_t i = mips_fetch(s, s->pc); mips_step(s); n++; if (is_fed(i)) fed = i; }    // up to a read that has to be fed
        mips_set_fcr31(&b.cpu, b.cpu.fcr31); run_all(&b.cpu, (int32_t)n); at += n;
        if (fed) { feed(&a, fed); feed(&b, fed); }
        if (differ(s, &b.cpu, false) || a.io_at != b.io_at || a.fail || b.fail || b.cpu.stop) {
            fprintf(stderr, "DIVERGENCE in the %u instructions from %08X, up to %u %s\n", n, from, at, b.cpu.stop ? b.cpu.stop : "");
            differ(s, &b.cpu, true); fprintf(stderr, "  device accesses %u, %u\n", a.io_at, b.io_at);
            return 1;
        }
    }
    if (memcmp(a.cpu.ram, b.cpu.ram, MIPS_RAM_SIZE)) {
        for (uint32_t i = 0; i < MIPS_RAM_SIZE; i++) if (a.cpu.ram[i] != b.cpu.ram[i]) { fprintf(stderr, "RAM differs at %06X\n", i); break; }
        return 1;
    }
    bool mame = replay_end(&b, win);
    printf("%s: MATCH%s, %u instructions in chunks of %u, %u device accesses; %u blocks (%u wide), %u instructions translated to %u + %u bytes, "
           "%.2f%% interpreted, %.1f%% waited (%u idle), %u page faults, %u hints\n", win, mame ? "" : " (but not MAME's end)", a.insns, chunk, b.io_at, dyn_stats.blocks, dyn_stats.wide, dyn_stats.insns, dyn_stats.code_bytes, dyn_stats.cold_bytes,
           100.0 * dyn_stats.interpreted / a.insns, 100.0 * dyn_stats.waited / a.insns, dyn_stats.idles, dyn_stats.page_faults, dyn_stats.hints);
    return 0;
}

// ---------------------------------------------------------------------------------------------------- fuzz
static uint32_t seed = 1;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static uint32_t fz_read(mips_t *s, uint32_t a, uint32_t mask) { uint32_t *h = s->host; *h = (*h ^ a ^ mask) * 16777619u; return *h & mask; }
static void fz_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) { uint32_t *h = s->host; *h = (*h ^ a ^ (v & mask) ^ mask << 1) * 16777619u; }
static uint32_t fz_count(mips_t *s) { return *(uint32_t *)s->host * 3; }

enum { N = 48, DATA = 0x100000, SPAN = 0x20000 };
// registers 16-23 are pointers and only move by multiples of 8; 24-25 point to devices or nowhere; the others hold anything
static int status;                       // 24 and 25 are for Status: 1 and EPC, 2 and what to change in it each time: FR
static bool devices;                     // more of the pointers to tile memory and ROM, and code that expects it
static bool narrow;                      // no register starts with a 64-bit value, as in the games nearly always
static uint64_t value(int n) {
    static const uint32_t v[] = { 0, 1, 2, 0x7fffffff, 0x80000000, 0xffffffff, 0x8000, 0xffff8000, 31, 32, 33, 63 };
    if (n >= 16 && n < 24) return (uint64_t)(int32_t)(0x80000000 + DATA + 0x8000 + (rnd() & 0xfff8));
    if ((n == 24 || n == 25) && devices && rnd() % 8) return (uint64_t)(int32_t)((rnd() & 1 ? 0xc0100000 : 0xc0500000) + 0x8000 + (rnd() & 0xff8));
    if (n == 24 || n == 25) { uint32_t k = rnd() % 4; return (uint64_t)(int32_t)((k == 0 ? 0xa0000000 + DATA : k == 1 ? 0xbf800000 : k == 2 ? 0xc0100000 : 0x00400000) + 0x8000 + (rnd() & 0xff8)); }
    uint32_t k = rnd() % 10, x = k < 5 ? v[rnd() % 12] : rnd();
    return !narrow && (k == 9 || k == 4) ? (uint64_t)rnd() << 32 | x : (uint64_t)(int32_t)x;
}
static uint64_t fvalue(void) {
    static const float v[] = { 0, -0.0f, 1, -1, 0.5f, 1.5f, 2.5f, -2.5f, 1e10f, -1e10f, 2147483648.0f, -2147483648.0f, 1e-40f, 1e38f };
    float a = rnd() % 4 ? v[rnd() % 14] : (float)(int32_t)rnd() / 65536; double d = a; uint64_t u; uint32_t x;
    switch (rnd() % 5) { case 4: return (uint64_t)((int64_t)(int32_t)rnd() >> rnd() % 32); case 0: memcpy(&u, &d, 8); return u; case 1: d = (double)(int32_t)rnd() * 1.0000001; memcpy(&u, &d, 8); return u; default: memcpy(&x, &a, 4); return (uint64_t)rnd() << 32 | x; }
}
static uint32_t reg(void) { return rnd() % 8 ? rnd() % 16 : rnd() % 4 ? 16 + rnd() % 8 : 26 + rnd() % 6; }      // any but 24, 25
static uint32_t dreg(void) { uint32_t n; do n = reg(); while (n >= 16 && n < 24); return n; }                   // not a pointer
static uint32_t insn(int left) {
    static const uint8_t imm[] = { 0x08, 0x09, 0x09, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x18, 0x19 };
    static const uint8_t sp[] = { 0x00, 0x02, 0x03, 0x04, 0x06, 0x07, 0x10, 0x11, 0x12, 0x13, 0x18, 0x19, 0x1a, 0x1b, 0x20, 0x21, 0x21, 0x22, 0x23, 0x24, 0x25, 0x25, 0x26, 0x27, 0x2a, 0x2b,
        0x2c, 0x2d, 0x2e, 0x2f, 0x38, 0x3a, 0x3b, 0x3c, 0x3e, 0x3f, 0x14, 0x16, 0x17, 0x1c, 0x1d, 0x0f };
    static const uint8_t ld[] = { 0x20, 0x21, 0x23, 0x23, 0x23, 0x24, 0x25, 0x27, 0x37, 0x31, 0x35 }, st[] = { 0x28, 0x29, 0x2b, 0x2b, 0x3f, 0x39, 0x3d };
    static const uint8_t br[] = { 4, 5, 5, 6, 7, 0x14, 0x15, 0x16, 0x17 }, ri[] = { 0, 1, 2, 3, 0x10, 0x11, 0x12, 0x13 };
    uint32_t k = rnd() % 64, base = status || rnd() % (devices ? 2 : 12) ? 16 + rnd() % 8 : 24 + rnd() % 2;
    if (k < 12) return (uint32_t)imm[rnd() % sizeof imm] << 26 | reg() << 21 | dreg() << 16 | (rnd() % 3 ? rnd() & 0xffff : (rnd() % 9 - 4) & 0xffff);
    if (k < 14) { uint32_t p = 16 + rnd() % 8; return 0x09u << 26 | p << 21 | (rnd() & 1 ? p : 16 + rnd() % 8) << 16 | ((rnd() % 128 - 64) * 8 & 0xffff); }
    if (k < 30) return reg() << 21 | reg() << 16 | dreg() << 11 | (rnd() & 31) << 6 | sp[rnd() % sizeof sp];
    if (k < 38) { uint32_t o = ld[rnd() % sizeof ld], al = o == 0x20 || o == 0x24 ? 0 : o == 0x21 || o == 0x25 ? 1 : o == 0x37 || o == 0x35 ? 7 : 3; return o << 26 | base << 21 | (o == 0x31 || o == 0x35 ? rnd() & 31 : dreg()) << 16 | (rnd() & (rnd() % 3 ? 0xff : 0xfff) & ~al) | (rnd() % 4 ? 0 : 0x8000); }
    if (k < 44) { uint32_t o = st[rnd() % sizeof st], al = o == 0x28 ? 0 : o == 0x29 ? 1 : o == 0x3f || o == 0x3d ? 7 : 3; return o << 26 | base << 21 | (o == 0x39 || o == 0x3d ? rnd() & 31 : reg()) << 16 | (rnd() & (rnd() % 3 ? 0xff : 0xfff) & ~al) | (rnd() % 4 ? 0 : 0x8000); }
    if (k < 54) {
        uint32_t f = rnd() & 31, t = rnd() & 31, d = rnd() & 31, fmt = rnd() % 3 ? 16 : 17;
        static const uint8_t fn[] = { 0, 1, 2, 3, 4, 5, 6, 7, 0x0d, 0x24, 0x20, 0x21, 0, 1, 2, 0x25, 0x0c };
        switch (rnd() % 8) {
        case 0: { static const uint8_t mv[] = { 0, 1, 2, 4, 5 }; uint32_t m = mv[rnd() % 5]; return 0x11u << 26 | m << 21 | (m < 3 ? dreg() : reg()) << 16 | (m == 2 ? 31 : f) << 11; }
        case 1: return 0x11u << 26 | (20u + rnd() % 2) << 21 | f << 11 | d << 6 | (0x20 + rnd() % 2);
        case 2: return 0x11u << 26 | fmt << 21 | t << 16 | f << 11 | 0x30 | (rnd() & 15);
        default: { uint32_t n = fn[rnd() % sizeof fn]; if (n == 0x20) fmt = 17; if (n == 0x21) fmt = 16; return 0x11u << 26 | fmt << 21 | t << 16 | f << 11 | d << 6 | n; }
        }
    }
    if (k < 56) { static const uint8_t c0[] = { 0, 4 }; uint32_t m = c0[rnd() & 1]; return 0x10u << 26 | m << 21 | dreg() << 16 | (m ? 14 : (rnd() & 1 ? 9 : 14)) << 11; }
    uint32_t skip = 1 + rnd() % (uint32_t)(left > 6 ? 6 : left < 1 ? 1 : left);     // a forward branch
    if (k < 57) return (2u + (rnd() & 1)) << 26 | 0x3000000 | skip;                 // made absolute by the caller
    if (k < 58) return 0x11u << 26 | 8u << 21 | (rnd() & 3) << 16 | skip;
    if (k < 60) return 1u << 26 | reg() << 21 | (uint32_t)ri[rnd() % 8] << 16 | skip;
    uint32_t o = br[rnd() % sizeof br]; return o << 26 | reg() << 21 | ((o & 3) < 2 ? reg() : 0) << 16 | skip;
}
static bool is_branch(uint32_t i) { uint32_t o = i >> 26; return (o >= 1 && o < 8) || (o >= 0x14 && o < 0x18) || (o == 0x11 && (i >> 21 & 31) == 8) || (!o && (i & 0x3e) == 8); }

static mips_t a, b, init; static uint8_t *rom, *ra, *rb; static uint32_t ha, hb;
static uint32_t *pa, *pb; static uint8_t sa[SHADOW_ALL] __attribute__((aligned(64))), sb[SHADOW_ALL] __attribute__((aligned(64)));

static uint32_t far_at, far_code[8], far_new;           // a function on another page, if far_at; its first instruction becomes far_new half way
static void both(uint32_t at, uint32_t v) { memcpy(ra + at, &v, 4); if (memcmp(rb + at, &v, 4)) memcpy(rb + at, &v, 4); }
// the interpreter for that many clocks or instructions. False: it came to an instruction that is not modelled, or by ERET to an odd address, and *n is what it did
static bool plain(mips_t *s, int32_t *n) {
    int32_t left = *n; bool ok = true;
    while (left > 0) { if (mips_irq_pending(s)) mips_take_irq(s); if (s->pc & 3) { ok = false; break; } left -= mips_step_cost(s); if (s->stop) { ok = false; break; } }
    *n -= left; return ok;
}
// Between two runs of a loop that may wait, some other code writes: into some of the 8-byte units, a part of each
static void meddle(uint8_t *ram, uint32_t h) {
    if (!dyn_idle[0]) return;
    for (uint32_t i = 0; i < SPAN; i += 8) { uint32_t x = (i + h) * 0x9e3779b1u; x ^= x >> 15; if (x & 1) ram[DATA + i + (x >> 8 & 7)] ^= (uint8_t)(x >> 16); }
}
static bool fails(const uint32_t *code, uint32_t at, uint32_t n, uint32_t h, bool all) {
    for (uint32_t i = 0; i < N; i++) { uint32_t be = code[i]; memcpy(ra + at + 4 * i, &be, 4); if (memcmp(rb + at + 4 * i, &be, 4)) memcpy(rb + at + 4 * i, &be, 4); }
    for (uint32_t i = 1; i < 4; i++) both(at - 4 * i, 0);
    if (far_at) for (uint32_t i = 0; i < 8; i++) both(far_at + 4 * i, far_code[i]);
    a = b = init; a.ram = ra; b.ram = rb; a.page = pa; b.page = pb; a.host = &ha; b.host = &hb; ha = hb = h;
    static uint8_t marks[SHADOW_SIZE / 64];
    if (init.shadow) { a.shadow = sa; b.shadow = sb; memset(sa + SHADOW_SIZE, 0, sizeof marks); memset(marks, 0, sizeof marks); memcpy(sb, sa, sizeof sb); }
    dyn_mark_devices(at & ~31u, 4 * N + 32, devices); mips_set_fcr31(&a, init.fcr31);
    int32_t half = (int32_t)(n - n / 2), rest = (int32_t)(n / 2); bool unseen = false;      // unseen: a page with marks and without its bit
    dyn_tiles_taken(&b); mips_set_fcr31(&b, init.fcr31);
    if (dyn_late) {                                     // the recompiler says how far it went
        dyn_run(&b, half); half = mips_ran(&b); if (far_at) memcpy(rb + far_at, &far_new, 4);
        if (h & 1) meddle(rb, h);
        dyn_run(&b, rest); rest = mips_ran(&b); mips_set_fcr31(&a, init.fcr31);
        int32_t x = half, y = rest; bool ok = plain(&a, &x); if (ok) { if (far_at) memcpy(ra + far_at, &far_new, 4); if (h & 1) meddle(ra, h); ok = plain(&a, &y); }
        if (!ok) { memcpy(ra, rb, MIPS_RAM_SIZE); memcpy(sa, sb, sizeof sa); return false; }
        if (x != half || y != rest) return true;
    } else {
        bool on = plain(&a, &half); if (on) { if (far_at) memcpy(ra + far_at, &far_new, 4); if (h & 1) meddle(ra, h); plain(&a, &rest); }
        mips_set_fcr31(&b, init.fcr31); dyn_run(&b, half);
        if (b.shadow) {
            for (uint32_t i = 0; i < SHADOW_SIZE / 64; i++) unseen |= sb[SHADOW_SIZE + i] != marks[i] && !(b.tile_pages[i >> 11] >> (i >> 6 & 31) & 1);
            memcpy(marks, sb + SHADOW_SIZE, sizeof marks); dyn_tiles_taken(&b);
        }
        if (on) { if (far_at) memcpy(rb + far_at, &far_new, 4); if (h & 1) meddle(rb, h); dyn_run(&b, rest); }
    }
    if (b.shadow) for (uint32_t i = 0; i < SHADOW_SIZE / 64; i++) unseen |= sb[SHADOW_SIZE + i] != marks[i] && !(b.tile_pages[i >> 11] >> (i >> 6 & 31) & 1);
    if (a.stop && b.stop) a.stop = b.stop = 0;
    return unseen || differ(&a, &b, false) || ha != hb || a.stop != b.stop || (a.shadow && memcmp(sa, sb, sizeof sa)) || memcmp(ra + DATA, rb + DATA, SPAN) || (all && memcmp(ra, rb, MIPS_RAM_SIZE));
}

static void lean(uint32_t *i, uint32_t skew) {
    uint32_t o = *i >> 26, b = *i >> 21 & 31, t = *i >> 16 & 31;
    if (o == 9 && b >> 3 == 2 && t >> 3 == 2 && b >> 2 != t >> 2) *i = (*i & ~(31u << 16)) | b << 16;
    if (b >> 2 == 5 && (o == 0x1a || o == 0x1b || (o >= 0x20 && o != 0x2f && o != 0x33))) *i = (*i & 0xffff0000) | ((*i - skew) & 0xffff);
}
static int fuzz(uint32_t cases) {
    ra = calloc(1, MIPS_RAM_SIZE); rb = dyn_alloc_ram(); rom = calloc(1, MIPS_PRG_SIZE); dyn_init();
    mips_init(&a); pa = a.page; mips_init(&b); pb = b.page;
    for (uint32_t i = 0; i < 0x20000; i++) rom[i] = (uint8_t)rnd();
    for (uint32_t i = 0; i < SPAN; i++) ra[DATA + i] = rb[DATA + i] = (uint8_t)rnd();
    for (uint32_t c = 0; c < cases; c++) {
        uint32_t s0 = seed, at = 0x200000 + (c & 0xff) * 0x1000 + (rnd() & 0xffc), code[N];
        if (!(c & 0xff)) {
            // the interrupt handler: one that turns them off, or one that only counts and comes again until the time is up
            static const uint32_t off[] = { 0x3c1a2400, 0x409a6000, 0x42000018 }, again[] = { 0x275a0001, 0x401b6000, 0x409b6000, 0x42000018 }; bool one = rnd() & 1;
            mips_clocks = rnd() & 1; dyn_late = rnd() % 3 == 0;
            dyn_reset(); for (uint32_t i = 0; i < 4; i++) { uint32_t be = one ? again[i] : i < 3 ? off[i] : 0; memcpy(ra + 0x180 + 4 * i, &be, 4); memcpy(rb + 0x180 + 4 * i, &be, 4); }
        }
        devices = rnd() % 3 == 0; status = !devices && rnd() % 3 == 0 ? 1 + rnd() % 2 : 0;
        far_at = 0; for (int i = 0; i < 8; i++) do far_code[i] = insn(1); while (is_branch(far_code[i]) || (far_code[i] >> 16 & 15) == 15 || (far_code[i] >> 11 & 15) == 15);     // not 15 and 31
        far_code[3 + rnd() % 4] = 0x03e00008; far_new = 0x24010000 | (rnd() & 0xfff);
        bool calls = rnd() % 3 == 0, loop = rnd() & 1;                          // some branches go back, most to where the code starts or a few instructions
        for (int i = 0; i < N; i++) {
            code[i] = i < 40 ? insn(39 - i) : i & 1 ? 0 : 0x1000ffffu - (uint32_t)(i - 40);       // back to 40
            if (i && is_branch(code[i - 1]) && is_branch(code[i])) code[i] = 0;                         // MAME's branch in a slot is not looked at
            if (loop && i > 1 && i < 39 && rnd() % 10 == 0 && !is_branch(code[i - 1])) {
                static const uint8_t o[] = { 4, 5, 5, 5, 6, 7, 1, 0x11, 0x14, 0x15, 0x15, 0x16, 0x17 }; uint32_t k = o[rnd() % sizeof o], to = rnd() % 2 ? 0 : (uint32_t)i - rnd() % (uint32_t)(i > 8 ? 8 : i);
                code[i] = k << 26 | (k == 0x11 ? 8u : reg()) << 21 | (k == 1 || k == 0x11 ? rnd() & 3 : (k & 3) < 2 ? (rnd() & 1 ? reg() : 0) : 0) << 16 | ((to - (uint32_t)i - 1) & 0xffff);
            }
            if (i < 40 && (code[i] >> 26 == 2 || code[i] >> 26 == 3)) code[i] = (code[i] & 0xfc000000) | (0x3ffffff & ((at >> 2) + (uint32_t)i + 1 + (code[i] & (code[i] & 0x300 ? 15 : 0xff))));
            if (calls && i < 26 && rnd() % 14 == 0 && !(i && is_branch(code[i - 1]))) {                 // a call and the function, which the code after the call runs into
                uint32_t gap = 2 + rnd() % 4, len = rnd() % 5, j = (uint32_t)i; code[j++] = 0x0c000000 | (0x3ffffff & ((at >> 2) + (uint32_t)i + gap));
                if (rnd() & 1) { far_at = at + 0x400000; code[i] = 0x0c000000 | far_at >> 2; }
                for (; j < (uint32_t)i + gap + len; j++) do code[j] = insn(1); while (is_branch(code[j]));
                code[j++] = 0x03e00008; do code[j] = insn(1); while (is_branch(code[j]));
                i = (int)j; continue;
            }
            if (i < 36 && rnd() % 60 == 0 && !(i && is_branch(code[i - 1]))) {                          // one with a jump between
                uint32_t f = (16 + rnd() % 8) << 21 | dreg() << 16, o = rnd() & 0xff;
                code[i] = 0x2cu << 26 | f | o; code[i + 1] = 2u << 26 | (0x3ffffff & ((at >> 2) + (uint32_t)i + 5)); i += 2; code[i] = 0x2du << 26 | f | (o + 7);
                continue;
            }
            if (status && i < 36 && rnd() % 16 == 0 && !(i && is_branch(code[i - 1]))) {                // Status; EPC and ERET. 24 and 25 have the values
                if (status == 2) { code[i++] = 0x0319c026; code[i] = 0x40986000; } else if (rnd() % 3) code[i] = 0x40986000; else { code[i] = 0x40997000; if (rnd() % 4) code[++i] = 0x42000018; }
                continue;
            }
            if (i < 38 && rnd() % 40 == 0) {                                                            // an unaligned pair
                static const uint32_t pair[4][3] = { { 0x1a, 0x1b, 7 }, { 0x2c, 0x2d, 7 }, { 0x22, 0x26, 3 }, { 0x2a, 0x2e, 3 } };
                const uint32_t *p = pair[rnd() % 4]; uint32_t f = (16 + rnd() % 8) << 21 | dreg() << 16, o = rnd() & 0xff;
                if (!(i && is_branch(code[i - 1]))) { code[i] = p[0] << 26 | f | o; code[++i] = p[1] << 26 | f | (o + p[2]); }
            }
        }
        // with calls r31 is always in the code: only a call or a step of a few instructions back or on changes it
        if (calls) for (int i = 0; i < 40; i++) if (code[i] >> 26 != 2 && code[i] >> 26 != 3 && code[i] != 0x03e00008 && ((code[i] >> 16 & 31) == 31 || (code[i] >> 11 & 31) == 31))
            code[i] = i && is_branch(code[i - 1]) && rnd() & 1 ? 0 : 0x3bff0000 | (rnd() & 0xc);
        bool idle = rnd() % 8 == 0;                     // a loop that may come to repeat, and is looked at
        if (idle) {
            uint32_t k = 1 + rnd() % 12; for (uint32_t i = 0; i < k; i++) do code[i] = insn(1); while (is_branch(code[i]) || code[i] >> 26 == 0x11 || code[i] >> 26 == 0x10);
            uint32_t c = 26 + rnd() % 6; code[k] = 0x10000000 | (0xffff & (0u - k - 1)); code[k + 1] = rnd() & 1 ? 0x09u << 26 | c << 21 | c << 16 | (rnd() & 0xffff) : insn(1);
            if (is_branch(code[k + 1])) code[k + 1] = 0;
        }
        if (calls && rnd() & 1) code[40] = 0x1000ffd7;   // round again
        bool fixed = !idle && rnd() % 3 == 0;           // accesses to fixed addresses: r15 is 0x80100000, by lui or already
        if (fixed) for (int i = 0; i < 40; i++) {
            uint32_t o = code[i] >> 26, t = code[i] >> 16 & 31;
            if (o != 2 && o != 3 && !(o == 0x11 && (code[i] >> 21 & 31) > 2) && (t == 15 || (!o && (code[i] >> 11 & 31) == 15))) code[i] = 0;
            if (is_branch(code[i]) || rnd() % 3 || (code[i] >> 26 >= 0x10 && code[i] >> 26 < 0x14)) continue;
            static const uint8_t ops[] = { 0x20, 0x21, 0x23, 0x24, 0x25, 0x37, 0x31, 0x35, 0x28, 0x29, 0x2b, 0x3f, 0x39, 0x3d }, al[] = { 0, 1, 3, 0, 1, 7, 3, 7, 0, 1, 3, 7, 3, 7 };
            uint32_t k = rnd() % sizeof ops, d = ops[k] == 0x31 || ops[k] == 0x35 || ops[k] == 0x39 || ops[k] == 0x3d ? rnd() & 31 : k < 8 ? dreg() : reg(); if ((d & 15) == 15) d = 1;
            if (rnd() % 6 == 0) { code[i] = (k & 1 ? 0x23u : 0x2bu) << 26 | 24u << 21 | (1 + rnd() % 14) << 16; continue; }       // another memory, without an offset
            code[i] = rnd() % 5 == 0 ? 0x3c0f8010 : (uint32_t)ops[k] << 26 | 15u << 21 | d << 16 | ((rnd() % 4 ? 0x400 + rnd() % 0x300 : rnd() & 0x7fff) & ~al[k]);
        }
        uint32_t skew = rnd() & 1 ? rnd() & 7 : 0;      // bases 20 to 23 are this much off, the offsets the other way
        for (int i = 0; skew && i < 48; i++) lean(i < 40 ? &code[i] : &far_code[i - 40], skew);
        dyn_idle[0] = idle ? 0x80000000 | at : 0;
        mips_t *s = &init; memset(s, 0, sizeof *s); s->page = pb;
        s->prg = s->bios = rom; s->io_read = fz_read; s->io_write = fz_write; s->count = fz_count;
        if (!c) { s->page = pa; mips_reset(s); s->page = pb; mips_reset(s); for (uint32_t k = 0; k < 0x400; k++) pa[0xc0100 + k] = pb[0xc0100 + k] = (0x20100 + k) << 12 | 7, pa[0xc0500 + k] = pb[0xc0500 + k] = (0x04000 + k) << 12 | 7; }
        s->shadow = rnd() % 4 ? sa : 0; if (!(c & 0xff)) memset(sa + SHADOW_SIZE, 0, SHADOW_ALL - SHADOW_SIZE);
        narrow = rnd() % 4; for (int i = 1; i < 32; i++) s->r[i] = value(i);
        for (int i = 20; i < 24; i++) s->r[i] += skew;
        if (fixed) s->r[15] = 0xffffffff80100000;
        if (calls) s->r[31] = (uint64_t)(int32_t)(0x80000000 | (at + 4 * (rnd() % 30)));
        if (status) { s->r[24] = SR_CU1 | (rnd() % 6 ? SR_FR : 0) | (rnd() & 0xff00) | (rnd() % 4 ? 1 : 0) | (rnd() % 8 ? 0 : rnd() & 6); s->r[25] = (uint64_t)(int32_t)(0x80000000 | (at + 4 * (rnd() % 40))); if (status == 2) s->r[25] = SR_FR; }
        for (int i = 0; i < 32; i++) s->f[i] = fvalue();
        s->hi = value(0); s->lo = value(0);
        s->pc = 0x80000000 | at; s->cp0[CP0_STATUS] = SR_CU1 | (rnd() % 16 ? SR_FR : 0); s->cp0[CP0_CONFIG] = 0xe460; s->cp0[CP0_CAUSE] = status && rnd() % 4 ? rnd() & 0xff00 : 0; s->cp0[CP0_ERROREPC] = s->pc; s->cp0[CP0_EPC] = s->pc; s->fcr31 = rnd() % 8 ? 0 : (rnd() & 3) | (rnd() & 0x400) | (rnd() & 0x800000);
        uint32_t n = 10 + rnd() % (idle ? 3000 : loop ? 400 : 70), h = rnd();
        if (!fails(code, at, n, h, c % 1000 == 0)) continue;
        for (int i = 0; i < 40; i++) {                  // leave out what the failure does not need
            uint32_t was = code[i]; if (!was) continue;
            code[i] = 0; memcpy(rb + DATA, ra + DATA, SPAN); dyn_reset();
            if (!fails(code, at, n, h, false)) code[i] = was;
        }
        memcpy(rb, ra, MIPS_RAM_SIZE); dyn_reset(); dyn_dump = getenv("DUMP"); bool again = fails(code, at, n, h, true);
        fprintf(stderr, "FUZZ case %u, seed %u, %u instructions%s%s\n", c, s0, n, again ? "" : " (not reproduced reduced)", ha != hb ? ", device accesses differ" : "");
        differ(&a, &b, true); if (a.stop != b.stop) fprintf(stderr, "  stop: interpreter %s, recompiler %s\n", a.stop ? a.stop : "-", b.stop ? b.stop : "-");
        fprintf(stderr, "  budget %d\n", b.budget); if (memcmp(ra + DATA, rb + DATA, SPAN)) fprintf(stderr, "  RAM differs\n");
        for (int i = 0; i < 40; i++) if (code[i]) fprintf(stderr, "  %08X %08X\n", init.pc + 4 * i, code[i]);
        for (int i = 0; i < 32; i++) fprintf(stderr, "%s%016llX", i % 4 ? " " : "\n  ", (unsigned long long)init.r[i]);
        for (int i = 0; i < 32; i++) fprintf(stderr, "%s%016llX", i % 4 ? " " : "\n F ", (unsigned long long)init.f[i]);
        fprintf(stderr, "\n  Status %08X FCR31 %08X HI %016llX LO %016llX\n", init.cp0[CP0_STATUS], init.fcr31, (unsigned long long)init.hi, (unsigned long long)init.lo); return 1;
    }
    printf("fuzz: MATCH, %u cases, %u blocks (%u wide), %u interpreted, %u page faults, %u hints, %u loops, %u idle\n", cases, dyn_stats.blocks, dyn_stats.wide, dyn_stats.interpreted, dyn_stats.page_faults, dyn_stats.hints, dyn_stats.loops, dyn_stats.idles);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    if (!strcmp(argv[1], "fuzz")) { if (argc > 3) seed = (uint32_t)strtoul(argv[3], 0, 0) * 2654435761u; return fuzz((uint32_t)atoi(argv[2])); }
    return window(argv[1], argv[2], argc > 3 ? (uint32_t)atoi(argv[3]) : 1000);
}
