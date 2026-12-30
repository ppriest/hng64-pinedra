// SPDX-License-Identifier: GPL-3.0-or-later
// VR4300 interpreter: the reference for the recompiler, and its fallback for rare instructions.
// Where MAME differs from NEC's manual, MAME's recompiler is followed ("MAME:").
#include "bus.h"
#include <fenv.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { EX_INT = 0, EX_MOD = 1, EX_TLBL = 2, EX_TLBS = 3, EX_SYS = 8, EX_BP = 9, EX_RI = 10, EX_CPU = 11, EX_TR = 13, EX_FPE = 15 };
enum { FCC = 1 << 23, FCR31_EN_DIV0 = 1 << 10 };

uint32_t mips_fetch(const mips_t *s, uint32_t va) {
    uint32_t e = s->page[va >> 12], a = (e & ~0xfffu) | (va & 0xffc);
    if (!(e & PAGE_READ)) return 0;
    const uint8_t *p = a < MIPS_RAM_SIZE ? s->ram + a : rom(s, a);
    return p ? word_at(p) : 0;
}

// -------------------------------------------------------------------------------------- exceptions
static void enter(mips_t *s, uint32_t code, uint32_t vec, uint32_t pc, bool slot) {
    uint32_t *c = s->cp0;
    c[CP0_CAUSE] = (c[CP0_CAUSE] & ~0x800000ffu) | code << 2 | (uint32_t)slot << 31;      // MAME: BD changes even if EXL was set
    if (c[CP0_STATUS] & SR_EXL) vec = 0x180; else c[CP0_EPC] = slot ? pc - 4 : pc;
    c[CP0_STATUS] |= SR_EXL;
    s->pc = (c[CP0_STATUS] & SR_BEV ? 0xbfc00200 : 0x80000000) + vec;
    s->in_slot = false;
}
void mips_set_irq(mips_t *s, uint32_t bit, bool on) { s->cp0[CP0_CAUSE] = on ? s->cp0[CP0_CAUSE] | bit : s->cp0[CP0_CAUSE] & ~bit; }
bool mips_irq_pending(const mips_t *s) {
    uint32_t sr = s->cp0[CP0_STATUS];
    return (s->cp0[CP0_CAUSE] & sr & 0xff00) && (sr & (SR_IE | SR_EXL | SR_ERL)) == SR_IE && !s->in_slot;
}
void mips_take_irq(mips_t *s) { enter(s, EX_INT, 0x180, s->pc, false); }

// --------------------------------------------------------------------------------------------- TLB
static void unmap(mips_t *s, int i, int half) {
    uint32_t at = s->tlb_at[i][half];
    if (!s->tlb_n[i][half]) return;
    for (int j = 0; j < TLB_ENTRIES; j++) for (int h = 0; h < 2; h++)      // MAME: the pages stay while another entry starts at the same one
        if ((j != i || h != half) && s->tlb_n[j][h] && s->tlb_at[j][h] == at) { s->tlb_n[i][half] = 0; return; }
    memset(s->page + at, 0, s->tlb_n[i][half] * 4);
    s->tlb_n[i][half] = 0;
}
void mips_tlb_map(mips_t *s, int i) {
    const tlb_t *t = &s->tlb[i];
    s->tlb_changes++;
    unmap(s, i, 0); unmap(s, i, 1);
    if ((t->hi & 0xff) != (s->cp0[CP0_ENTRYHI] & 0xff) && !(t->lo[0] & t->lo[1] & 1)) return;
    uint32_t vpn = t->hi >> 13 << 1, n = (t->mask >> 13 & 0xfff) + 1;
    for (int h = 0; h < 2; h++) {
        uint32_t at = vpn + n * (uint32_t)h, e = PAGE_FIXED;
        if (at + n > 0x80000 && at < 0xc0000) continue;                     // kseg0 and kseg1 are not translated
        if (at + n > 0x100000) continue;
        if (t->lo[h] & 2) e |= PAGE_READ | (t->lo[h] & 4 ? PAGE_WRITE : 0);
        e |= t->lo[h] >> 6 << 12;
        for (uint32_t k = 0; k < n; k++) s->page[at + k] = e + (k << 12);
        s->tlb_at[i][h] = at; s->tlb_n[i][h] = n;
    }
}
static void tlb_write(mips_t *s, uint32_t i) {
    if (i >= TLB_ENTRIES) return;
    const uint32_t *c = s->cp0;
    s->tlb[i] = (tlb_t){ c[CP0_PAGEMASK], c[CP0_ENTRYHI] & ~(c[CP0_PAGEMASK] & 0x1ffe000), { c[CP0_ENTRYLO0], c[CP0_ENTRYLO1] } };
    mips_tlb_map(s, (int)i);
}
static void tlb_probe(mips_t *s) {
    uint32_t hi = s->cp0[CP0_ENTRYHI];
    s->cp0[CP0_INDEX] = 0x80000000;
    for (uint32_t i = 0; i < TLB_ENTRIES; i++) {
        const tlb_t *t = &s->tlb[i];
        uint32_t m = ~(t->mask >> 13 & 0xfff) << 13;
        if ((t->hi & m) == (hi & m) && ((t->hi & 0xff) == (hi & 0xff) || (t->lo[0] & t->lo[1] & 1))) { s->cp0[CP0_INDEX] = i; return; }
    }
}

bool mips_init(mips_t *s) { memset(s, 0, sizeof *s); return (s->page = calloc(1 << 20, 4)) != 0; }

void mips_reset(mips_t *s) {
    memset(s->r, 0, sizeof s->r); memset(s->f, 0, sizeof s->f); memset(s->cp0, 0, sizeof s->cp0);
    s->hi = s->lo = 0; s->in_slot = false; s->llbit = s->tlb_seed = 0; s->stop = 0;
    s->pc = 0xbfc00000;
    s->cp0[CP0_STATUS] = SR_BEV | SR_ERL; s->cp0[CP0_COMPARE] = ~0u; s->cp0[CP0_PRID] = 0xb00;
    s->cp0[CP0_CONFIG] = 0xe460;                                            // MAME: bits 23:16 read 0
    mips_set_fcr31(s, 0);
    memset(s->page, 0, 4 << 20); memset(s->tlb_n, 0, sizeof s->tlb_n);
    for (int i = 0; i < TLB_ENTRIES; i++) s->tlb[i] = (tlb_t){ 0, ~0u, { 0xfffffff8, 0xfffffff8 } };
    for (uint32_t k = 0; k < 0x40000; k++) s->page[0x80000 + k] = (k & 0x1ffff) << 12 | PAGE_READ | PAGE_WRITE | PAGE_FIXED;
}

// ------------------------------------------------------------------------------------- translation
typedef struct { mips_t *s; uint32_t pc; bool slot; } at_t;                 // the instruction running, for its exceptions

static void raise_ex(const at_t *x, uint32_t code) { enter(x->s, code, 0x180, x->pc, x->slot); }

static bool translate(const at_t *x, uint32_t *a, bool write) {
    mips_t *s = x->s; uint32_t e = s->page[*a >> 12], va = *a;
    if (e & (write ? PAGE_WRITE : PAGE_READ)) { *a = (e & ~0xfffu) | (va & 0xfff); return true; }
    s->cp0[CP0_BADVADDR] = va;
    s->cp0[CP0_ENTRYHI] = (s->cp0[CP0_ENTRYHI] & 0x1fff) | (va & 0xffffe000);
    s->cp0[CP0_CONTEXT] = (s->cp0[CP0_CONTEXT] & ~0x7ffff0u) | (va >> 9 & 0x7ffff0);
    if (write && (e & PAGE_READ)) enter(s, EX_MOD, 0x180, x->pc, x->slot);
    else enter(s, write ? EX_TLBS : EX_TLBL, e & PAGE_FIXED ? 0x180 : 0, x->pc, x->slot);
    return false;
}
// MAME: an address that is not aligned does not trap; the low bits are dropped
static bool load(const at_t *x, uint32_t a, int size, uint64_t *v) {
    if (!translate(x, &a, false)) return false;
    mips_t *s = x->s;
    if (size == 4) *v = rd(s, a & ~3u, ~0u);
    else if (size == 8) { a &= ~7u; *v = (uint64_t)rd(s, a, ~0u) << 32; *v |= rd(s, a + 4, ~0u); }
    else if (size == 2) { int sh = a & 2 ? 0 : 16; *v = rd(s, a & ~3u, 0xffffu << sh) >> sh & 0xffff; }
    else { int sh = 24 - 8 * (a & 3); *v = rd(s, a & ~3u, 0xffu << sh) >> sh & 0xff; }
    return true;
}
static bool store(const at_t *x, uint32_t a, int size, uint64_t v) {
    if (!translate(x, &a, true)) return false;
    mips_t *s = x->s; uint32_t w = (uint32_t)v;
    if (size == 4) wr(s, a & ~3u, w, ~0u);
    else if (size == 8) { a &= ~7u; wr(s, a, (uint32_t)(v >> 32), ~0u); wr(s, a + 4, w, ~0u); }
    else if (size == 2) { int sh = a & 2 ? 0 : 16; wr(s, a & ~3u, (w & 0xffff) << sh, 0xffffu << sh); }
    else { int sh = 24 - 8 * (a & 3); wr(s, a & ~3u, (w & 0xff) << sh, 0xffu << sh); }
    return true;
}
// the bytes of the aligned word or doubleword at a that mask names; a half with none is not on the bus
static bool load_mask(const at_t *x, uint32_t a, bool dbl, uint64_t mask, uint64_t *v) {
    if (!translate(x, &a, false)) return false;
    if (!dbl) { *v = rd(x->s, a, (uint32_t)mask); return true; }
    *v = 0;
    if (mask >> 32) *v = (uint64_t)rd(x->s, a, (uint32_t)(mask >> 32)) << 32;
    if ((uint32_t)mask) *v |= rd(x->s, a + 4, (uint32_t)mask);
    return true;
}
static void store_mask(const at_t *x, uint32_t a, bool dbl, uint64_t mask, uint64_t v) {
    if (!translate(x, &a, true)) return;
    if (!dbl) { wr(x->s, a, (uint32_t)v, (uint32_t)mask); return; }
    if (mask >> 32) wr(x->s, a, (uint32_t)(v >> 32), (uint32_t)(mask >> 32));
    if ((uint32_t)mask) wr(x->s, a + 4, (uint32_t)v, (uint32_t)mask);
}

// -------------------------------------------------------------------------------------------- COP0
static uint64_t cp0_get(mips_t *s, uint32_t i) {
    if (i == CP0_COUNT) return (uint64_t)(int32_t)s->count(s);
    if (i == CP0_RANDOM) {                                                  // MAME: from Count, and as if there were 48 entries
        uint32_t w = s->cp0[CP0_WIRED] & 63;
        return w < 48 ? (s->count(s) % (48 - w) + w) & 63 : 47;
    }
    return (uint64_t)(int32_t)s->cp0[i];
}
static void cp0_set(mips_t *s, uint32_t i, uint32_t v) {
    uint32_t *c = s->cp0;
    switch (i) {
    case CP0_CAUSE: c[i] = (c[i] & 0xfc00) | (v & ~0xfc00u); break;         // MAME: all but the hardware lines can be written
    case CP0_COUNT: c[i] = v; if (s->timer_changed) s->timer_changed(s); break;
    case CP0_COMPARE: c[i] = v; c[CP0_CAUSE] &= ~(uint32_t)CAUSE_IP7; if (s->timer_changed) s->timer_changed(s); break;
    case CP0_PRID: break;
    case CP0_CONFIG: c[i] = (c[i] & ~7u) | (v & 7); break;
    case CP0_ENTRYHI: {
        bool asid = (c[i] ^ v) & 0xff;
        c[i] = v;
        if (asid) for (int e = 0; e < TLB_ENTRIES; e++) if (!(s->tlb[e].lo[0] & s->tlb[e].lo[1] & 1)) mips_tlb_map(s, e);
        break; }
    default: c[i] = v;
    }
}
static void cop0(mips_t *s, uint32_t i, const at_t *x) {
    uint32_t rt = i >> 16 & 31, rd_ = i >> 11 & 31;
    switch (i >> 21 & 31) {
    case 0: case 1: if (rt) s->r[rt] = cp0_get(s, rd_); return;
    case 4: case 5: cp0_set(s, rd_, (uint32_t)s->r[rt]); return;
    default:
        if (!(i >> 25 & 1)) break;
        switch (i & 0x1ffffff) {
        case 0x01: { uint32_t e = s->cp0[CP0_INDEX] & 63;
            if (e < TLB_ENTRIES) { s->cp0[CP0_PAGEMASK] = s->tlb[e].mask; s->cp0[CP0_ENTRYHI] = s->tlb[e].hi;
                                   s->cp0[CP0_ENTRYLO0] = s->tlb[e].lo[0]; s->cp0[CP0_ENTRYLO1] = s->tlb[e].lo[1]; }
            return; }
        case 0x02: tlb_write(s, s->cp0[CP0_INDEX] & 63); return;
        case 0x06: { uint32_t w = s->cp0[CP0_WIRED] & 63, e = TLB_ENTRIES - 1;
            if (w < TLB_ENTRIES) { s->tlb_seed = 214013 * s->tlb_seed + 2531011; e = (s->tlb_seed >> 16 & 63) % (TLB_ENTRIES - w) + w; }
            tlb_write(s, e); return; }
        case 0x08: tlb_probe(s); return;
        case 0x18: s->llbit = 0;
            if (s->cp0[CP0_STATUS] & SR_ERL) { s->cp0[CP0_STATUS] &= ~(uint32_t)SR_ERL; s->pc = s->cp0[CP0_ERROREPC]; }
            else { s->cp0[CP0_STATUS] &= ~(uint32_t)SR_EXL; s->pc = s->cp0[CP0_EPC]; }
            return;
        case 0x20: return;
        }
    }
    raise_ex(x, EX_RI); s->stop = "COP0 instruction";
}

// -------------------------------------------------------------------------------------------- COP1
static inline float  as_f(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static inline double as_d(uint64_t v) { double d; memcpy(&d, &v, 8); return d; }
static inline uint32_t f_as(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static inline uint64_t d_as(double d) { uint64_t v; memcpy(&v, &d, 8); return v; }

static inline bool fr1(const mips_t *s) { return s->cp0[CP0_STATUS] & SR_FR; }
static inline uint32_t get32(const mips_t *s, uint32_t i) { return fr1(s) ? (uint32_t)s->f[i] : (uint32_t)(s->f[i & 30] >> (i & 1) * 32); }
static inline uint64_t get64(const mips_t *s, uint32_t i) { return s->f[fr1(s) ? i : i & 30]; }
static inline void set32(mips_t *s, uint32_t i, uint32_t v) {               // the other half stays
    if (fr1(s)) s->f[i] = (s->f[i] & 0xffffffff00000000) | v;
    else { int sh = (i & 1) * 32; s->f[i & 30] = (s->f[i & 30] & ~(0xffffffffull << sh)) | (uint64_t)v << sh; }
}
static inline void set64(mips_t *s, uint32_t i, uint64_t v) { s->f[fr1(s) ? i : i & 30] = v; }

void mips_set_fcr31(mips_t *s, uint32_t v) {
    static const int mode[4] = { FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD };
    s->fcr31 = v; fesetround(mode[v & 3]);
}
static double round_to(double d, int how) {                                 // 0 nearest even, 1 zero, 2 up, 3 down, 4 as FCR31 says
    int was;
    switch (how) {
    case 0: was = fegetround(); fesetround(FE_TONEAREST); d = nearbyint(d); fesetround(was); return d;
    case 1: return trunc(d);  case 2: return ceil(d);  case 3: return floor(d);
    default: return nearbyint(d);
    }
}
// MAME: out of range or not a number gives the most negative integer
static uint32_t to_w(double d) { return d >= -2147483648.0 && d <= 2147483647.0 ? (uint32_t)(int32_t)d : 0x80000000; }
static uint64_t to_l(double d) { return d >= -9223372036854775808.0 && d < 9223372036854775808.0 ? (uint64_t)(int64_t)d : 0x8000000000000000; }

// Which NaN an operation passes on: a signalling one first, then the first operand's, made quiet. This is the ARM's rule; MAME's host, an x86,
// takes the first operand's even if only the other one is signalling. Written out because the compiler may swap a and b.
static uint32_t nan32(uint32_t a, uint32_t b) {
    bool an = a << 1 > 0xff000000, bn = b << 1 > 0xff000000;
    return (an && !(a >> 22 & 1) ? a : bn && !(b >> 22 & 1) ? b : an ? a : b) | 1u << 22;
}
static uint64_t nan64(uint64_t a, uint64_t b) {
    bool an = a << 1 > 0xffe0000000000000, bn = b << 1 > 0xffe0000000000000;
    return (an && !(a >> 51 & 1) ? a : bn && !(b >> 51 & 1) ? b : an ? a : b) | 1ull << 51;
}

static void cop1(mips_t *s, uint32_t i, const at_t *x) {
    uint32_t rt = i >> 16 & 31, fs = i >> 11 & 31, fd = i >> 6 & 31, fn = i & 63;
    switch (i >> 21 & 31) {
    case 0: if (rt) s->r[rt] = (uint64_t)(int32_t)get32(s, fs); return;
    case 1: if (rt) s->r[rt] = get64(s, fs); return;
    case 2: if (rt) s->r[rt] = (uint64_t)(int32_t)(fs == 31 ? s->fcr31 : fs == 0 ? 0xb00 : 0); return;
    case 4: set32(s, fs, (uint32_t)s->r[rt]); return;
    case 5: set64(s, fs, s->r[rt]); return;
    case 6: if (fs == 31) mips_set_fcr31(s, (uint32_t)s->r[rt]); else s->stop = "CTC1 to a register other than 31"; return;
    case 8:
        if (!!(s->fcr31 & FCC) == (int)(i >> 16 & 1)) { s->target = x->pc + 4 + ((uint32_t)(int16_t)i << 2); s->in_slot = true; }
        else if (i >> 17 & 1) s->pc += 4;
        return;
    }
    bool dbl = i >> 21 & 1, integer = i >> 23 & 1;                          // formats: 16 S, 17 D, 20 W, 21 L
    if (fn >= 0x30) {
        bool lt, eq, un;
        if (dbl) { double a = as_d(get64(s, fs)), b = as_d(get64(s, rt)); lt = a < b; eq = a == b; un = isunordered(a, b); }
        else { float a = as_f(get32(s, fs)), b = as_f(get32(s, rt)); lt = a < b; eq = a == b; un = isunordered(a, b); }
        bool c = ((fn & 1) && un) || ((fn & 2) && eq) || ((fn & 4) && lt);
        s->fcr31 = c ? s->fcr31 | FCC : s->fcr31 & ~(uint32_t)FCC;
        return;
    }
    if (fn >= 0x20) {
        double v = 0; int64_t n = 0;
        if (integer) n = dbl ? (int64_t)get64(s, fs) : (int32_t)get32(s, fs);
        else v = dbl ? as_d(get64(s, fs)) : as_f(get32(s, fs));
        switch (fn) {
        case 0x20: set32(s, fd, f_as(!integer ? (float)v : n != (int32_t)n ? (float)n : (float)(int32_t)n)); return;     // not all by way of 64 bits: on the ARM that ignores the rounding mode
        case 0x21: set64(s, fd, d_as(!integer ? v : dbl ? (double)n : (double)(int32_t)n)); return;
        case 0x24: set32(s, fd, to_w(round_to(v, 4))); return;
        case 0x25: set64(s, fd, to_l(round_to(v, 4))); return;
        }
    } else if (fn >= 8 && fn < 16) {
        double v = round_to(dbl ? as_d(get64(s, fs)) : as_f(get32(s, fs)), fn & 3);
        if (fn < 12) set64(s, fd, to_l(v)); else set32(s, fd, to_w(v));
        return;
    } else if (fn < 8) {
        if (fn == 3 && !(dbl ? get64(s, rt) : get32(s, rt)) && (s->fcr31 & FCR31_EN_DIV0)) {   // MAME: only +0 traps, and it is the only FP trap
            s->fcr31 = (s->fcr31 & ~0x3f07cu) | 0x20 | 0x8000; raise_ex(x, EX_FPE); return;
        }
        if (dbl) {                                                          // 7, MAME: NEG of either zero gives -0
            uint64_t p = get64(s, fs), q = get64(s, rt); double a = as_d(p), b = as_d(q);
            if (fn < 4 && isunordered(a, b)) { set64(s, fd, nan64(p, q)); return; }
            switch (fn) {
            case 0: p = d_as(a + b); break;  case 1: p = d_as(a - b); break;  case 2: p = d_as(a * b); break;  case 3: p = d_as(a / b); break;
            case 4: p = d_as(sqrt(a)); break;  case 5: p &= ~(1ull << 63); break;  case 7: p = a == 0 ? 1ull << 63 : p ^ 1ull << 63; break;
            }
            set64(s, fd, p);
        } else {
            uint32_t p = get32(s, fs), q = get32(s, rt); float a = as_f(p), b = as_f(q);
            if (fn < 4 && isunordered(a, b)) { set32(s, fd, nan32(p, q)); return; }
            switch (fn) {
            case 0: p = f_as(a + b); break;  case 1: p = f_as(a - b); break;  case 2: p = f_as(a * b); break;  case 3: p = f_as(a / b); break;
            case 4: p = f_as(sqrtf(a)); break;  case 5: p &= 0x7fffffff; break;  case 7: p = a == 0 ? 0x80000000 : p ^ 0x80000000; break;
            }
            set32(s, fd, p);
        }
        return;
    }
    raise_ex(x, EX_RI); s->stop = "COP1 instruction";
}

// --------------------------------------------------------------------------------------- the rest
static void mul128(uint64_t a, uint64_t b, bool sign, uint64_t *lo, uint64_t *hi) {
    uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    uint64_t t = al * bl, m = ah * bl + (t >> 32), n = al * bh + (uint32_t)m;
    *lo = n << 32 | (uint32_t)t; *hi = ah * bh + (m >> 32) + (n >> 32);
    if (sign) { if ((int64_t)a < 0) *hi -= b; if ((int64_t)b < 0) *hi -= a; }
}

#define SX(v) ((uint64_t)(int64_t)(int32_t)(v))
#define BRANCH(c) do { if (c) { s->target = pc + 4 + (imm << 2); s->in_slot = true; } } while (0)
#define LIKELY(c) do { if (c) { s->target = pc + 4 + (imm << 2); s->in_slot = true; } else s->pc = pc + 8; } while (0)
#define TRAP(c) do { if (c) raise_ex(&x, EX_TR); } while (0)

static void special(mips_t *s, uint32_t i, at_t x) {
    uint32_t pc = x.pc, d = i >> 11 & 31, sh = i >> 6 & 31;
    uint64_t rs = s->r[i >> 21 & 31], rt = s->r[i >> 16 & 31], v;
    uint32_t a = (uint32_t)rs, b = (uint32_t)rt;
    switch (i & 63) {
    case 0x00: v = SX(b << sh); break;
    case 0x02: v = SX(b >> sh); break;
    case 0x03: v = SX((int32_t)b >> sh); break;
    case 0x04: v = SX(b << (a & 31)); break;
    case 0x06: v = SX(b >> (a & 31)); break;
    case 0x07: v = SX((int32_t)b >> (a & 31)); break;
    case 0x08: s->target = a; s->in_slot = true; return;
    case 0x09: s->target = a; s->in_slot = true; v = SX(pc + 8); break;
    case 0x0c: raise_ex(&x, EX_SYS); return;
    case 0x0d: raise_ex(&x, EX_BP); return;
    case 0x0f: return;
    case 0x10: v = s->hi; break;
    case 0x11: s->hi = rs; return;
    case 0x12: v = s->lo; break;
    case 0x13: s->lo = rs; return;
    case 0x14: v = rt << (a & 63); break;
    case 0x16: v = rt >> (a & 63); break;
    case 0x17: v = (uint64_t)((int64_t)rt >> (a & 63)); break;
    case 0x18: v = (uint64_t)((int64_t)(int32_t)a * (int32_t)b); s->lo = SX(v); s->hi = SX(v >> 32); return;
    case 0x19: v = (uint64_t)a * b; s->lo = SX(v); s->hi = SX(v >> 32); return;
    case 0x1a:                                                              // by zero: LO and HI stay. MAME leaves them undefined, as NEC does
        if (!b) ;
        else if (a == 0x80000000 && b == ~0u) { s->lo = SX(a); s->hi = 0; }
        else { s->lo = SX((int32_t)a / (int32_t)b); s->hi = SX((int32_t)a % (int32_t)b); }
        return;
    case 0x1b: if (b) { s->lo = SX(a / b); s->hi = SX(a % b); } return;
    case 0x1c: mul128(rs, rt, true, &s->lo, &s->hi); return;
    case 0x1d: mul128(rs, rt, false, &s->lo, &s->hi); return;
    case 0x1e:
        if (!rt) ;
        else if (rs == 1ull << 63 && rt == ~0ull) { s->lo = rs; s->hi = 0; }
        else { s->lo = (uint64_t)((int64_t)rs / (int64_t)rt); s->hi = (uint64_t)((int64_t)rs % (int64_t)rt); }
        return;
    case 0x1f: if (rt) { s->lo = rs / rt; s->hi = rs % rt; } return;
    case 0x20: case 0x21: v = SX(a + b); break;                             // MAME: ADD and the like do not trap
    case 0x22: case 0x23: v = SX(a - b); break;
    case 0x24: v = rs & rt; break;
    case 0x25: v = rs | rt; break;
    case 0x26: v = rs ^ rt; break;
    case 0x27: v = ~(rs | rt); break;
    case 0x2a: v = (int64_t)rs < (int64_t)rt; break;
    case 0x2b: v = rs < rt; break;
    case 0x2c: case 0x2d: v = rs + rt; break;
    case 0x2e: case 0x2f: v = rs - rt; break;
    case 0x30: TRAP((int64_t)rs >= (int64_t)rt); return;
    case 0x31: TRAP(rs >= rt); return;
    case 0x32: TRAP((int64_t)rs < (int64_t)rt); return;
    case 0x33: TRAP(rs < rt); return;
    case 0x34: TRAP(rs == rt); return;
    case 0x36: TRAP(rs != rt); return;
    case 0x38: v = rt << sh; break;
    case 0x3a: v = rt >> sh; break;
    case 0x3b: v = (uint64_t)((int64_t)rt >> sh); break;
    case 0x3c: v = rt << (sh + 32); break;
    case 0x3e: v = rt >> (sh + 32); break;
    case 0x3f: v = (uint64_t)((int64_t)rt >> (sh + 32)); break;
    default: raise_ex(&x, EX_RI); s->stop = "SPECIAL instruction"; return;
    }
    if (d) s->r[d] = v;
}

void mips_step(mips_t *s) {
    at_t x = { s, s->pc, s->in_slot };
    uint32_t pc = x.pc, f = pc;
    if (!translate(&x, &f, false)) return;
    const uint8_t *p = f < MIPS_RAM_SIZE ? s->ram + f : rom(s, f);
    if (!p) { s->stop = "code outside RAM and ROM"; return; }
    uint32_t i = word_at(p), rt = i >> 16 & 31, imm = (uint32_t)(int16_t)i;
    uint64_t rs = s->r[i >> 21 & 31], tv = s->r[rt], v = 0;
    uint32_t ea = (uint32_t)rs + imm;
    s->pc = x.slot ? s->target : pc + 4; s->in_slot = false;

    switch (i >> 26) {
    case 0x00: special(s, i, x); return;
    case 0x01: {
        int64_t n = (int64_t)rs; uint64_t im = SX(imm);
        switch (rt) {
        case 0x10: case 0x11: case 0x12: case 0x13: s->r[31] = SX(pc + 8); break;
        case 0x08: TRAP(n >= (int64_t)im); return;
        case 0x09: TRAP(rs >= im); return;
        case 0x0a: TRAP(n < (int64_t)im); return;
        case 0x0b: TRAP(rs < im); return;
        case 0x0c: TRAP(rs == im); return;
        case 0x0e: TRAP(rs != im); return;
        case 0: case 1: case 2: case 3: break;
        default: raise_ex(&x, EX_RI); s->stop = "REGIMM instruction"; return;
        }
        if (rt & 2) LIKELY((n < 0) != (rt & 1)); else BRANCH((n < 0) != (rt & 1));
        return; }
    case 0x03: s->r[31] = SX(pc + 8);   // fallthrough
    case 0x02: s->target = ((pc + 4) & 0xf0000000) | (i & 0x3ffffff) << 2; s->in_slot = true; return;
    case 0x04: BRANCH(rs == tv); return;
    case 0x05: BRANCH(rs != tv); return;
    case 0x06: BRANCH((int64_t)rs <= 0); return;
    case 0x07: BRANCH((int64_t)rs > 0); return;
    case 0x14: LIKELY(rs == tv); return;
    case 0x15: LIKELY(rs != tv); return;
    case 0x16: LIKELY((int64_t)rs <= 0); return;
    case 0x17: LIKELY((int64_t)rs > 0); return;
    case 0x08: case 0x09: v = SX(ea); break;
    case 0x0a: v = (int64_t)rs < (int64_t)SX(imm); break;
    case 0x0b: v = rs < SX(imm); break;
    case 0x0c: v = rs & (uint16_t)i; break;
    case 0x0d: v = rs | (uint16_t)i; break;
    case 0x0e: v = rs ^ (uint16_t)i; break;
    case 0x0f: v = SX(i << 16); break;
    case 0x18: case 0x19: v = rs + SX(imm); break;
    case 0x10: cop0(s, i, &x); return;
    case 0x11: cop1(s, i, &x); return;                                      // MAME: with these options, usable whatever Status says

    case 0x20: if (!load(&x, ea, 1, &v)) return; v = (uint64_t)(int8_t)v; break;
    case 0x21: if (!load(&x, ea, 2, &v)) return; v = (uint64_t)(int16_t)v; break;
    case 0x30: s->cp0[CP0_LLADDR] = ea; if (!load(&x, ea, 4, &v)) return; s->llbit = 1; v = SX(v); break;
    case 0x23: if (!load(&x, ea, 4, &v)) return; v = SX(v); break;
    case 0x24: if (!load(&x, ea, 1, &v)) return; break;
    case 0x25: if (!load(&x, ea, 2, &v)) return; break;
    case 0x27: if (!load(&x, ea, 4, &v)) return; break;
    case 0x34: s->cp0[CP0_LLADDR] = ea; if (!load(&x, ea, 8, &v)) return; s->llbit = 1; break;
    case 0x37: if (!load(&x, ea, 8, &v)) return; break;
    case 0x22: { int sh = 8 * (ea & 3); uint32_t m = ~0u << sh;
        if (!load_mask(&x, ea & ~3u, false, m >> sh, &v)) return; v = SX(((uint32_t)tv & ~m) | (uint32_t)v << sh); break; }
    case 0x26: { int sh = 8 * (~ea & 3); uint32_t m = ~0u >> sh;
        if (!load_mask(&x, ea & ~3u, false, m << sh, &v)) return; v = SX(((uint32_t)tv & ~m) | (uint32_t)v >> sh); break; }
    case 0x1a: { int sh = 8 * (ea & 7); uint64_t m = ~0ull << sh;
        if (!load_mask(&x, ea & ~7u, true, m >> sh, &v)) return; v = (tv & ~m) | v << sh; break; }
    case 0x1b: { int sh = 8 * (~ea & 7); uint64_t m = ~0ull >> sh;
        if (!load_mask(&x, ea & ~7u, true, m << sh, &v)) return; v = (tv & ~m) | v >> sh; break; }

    case 0x28: store(&x, ea, 1, tv); return;
    case 0x29: store(&x, ea, 2, tv); return;
    case 0x2b: store(&x, ea, 4, tv); return;
    case 0x3f: store(&x, ea, 8, tv); return;
    case 0x2a: { int sh = 8 * (ea & 3); store_mask(&x, ea & ~3u, false, ~0u >> sh, (uint32_t)tv >> sh); return; }
    case 0x2e: { int sh = 8 * (~ea & 3); store_mask(&x, ea & ~3u, false, ~0u << sh, (uint32_t)tv << sh); return; }
    case 0x2c: { int sh = 8 * (ea & 7); store_mask(&x, ea & ~7u, true, ~0ull >> sh, tv >> sh); return; }
    case 0x2d: { int sh = 8 * (~ea & 7); store_mask(&x, ea & ~7u, true, ~0ull << sh, tv << sh); return; }
    case 0x38: case 0x3c:
        if (s->llbit && s->cp0[CP0_LLADDR] == ea) { if (!store(&x, ea, i >> 26 == 0x38 ? 4 : 8, tv)) return; v = 1; }
        break;

    case 0x31: if (load(&x, ea, 4, &v)) set32(s, rt, (uint32_t)v); return;
    case 0x35: if (load(&x, ea, 8, &v)) set64(s, rt, v); return;
    case 0x39: store(&x, ea, 4, get32(s, rt)); return;
    case 0x3d: store(&x, ea, 8, get64(s, rt)); return;
    case 0x2f: case 0x33: return;                                           // CACHE, PREF
    default: raise_ex(&x, EX_RI); s->stop = "primary opcode"; return;
    }
    if (rt) s->r[rt] = v;
}

bool mips_clocks;
int mips_step_cost(mips_t *s) {
    if (!mips_clocks) { mips_step(s); return 1; }
    uint32_t i = mips_fetch(s, s->pc), pc = s->pc; int n = mips_cost(i); mips_step(s);
    return n + (mips_likely(i) && s->pc == pc + 8);     // annulled
}
