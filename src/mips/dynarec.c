// SPDX-License-Identifier: GPL-3.0-or-later
// A block runs from its entry to a jump, or to an instruction left to the interpreter; conditional branches leave through
// stubs, so a block has one entry and several exits. A branch and its delay slot are translated as one.
//
//   r0 r12 lr  scratch      r1-r8 r10  MIPS registers, by block      r9  budget left      r11  mips_t
//   d0-d31     f0-f31 (Status.FR set), always; f13 and f15 stay in mips_t, d13 and d15 are scratch
//
// 64 bits: a register's upper half is `sign` (the lower half's sign, kept nowhere), or a value of its own, in a host
// register or in r[]. Blocks come in two kinds. Between narrow ones every register is `sign` and the upper halves in r[]
// are stale; between wide ones r[] has them all. A narrow block that ends with a real 64-bit value goes on to a wide one
// (widened), and the first jump to a register that finds none left goes back to narrow (dispatch_wide).
//
// RAM is at the host address of kseg0, so an address needs one compare, once for each base register, and an unmapped
// 64 KB on either side covers the offsets. What fails the compare goes through dyn_load and dyn_store. The first time
// it does, the block is translated again with that instruction marked: a device's pointer promises nothing. Marked ones look in
// direct_rd and direct_wr first, which have the host addresses of ROM and tile memory.
//
// A loop that only waits for memory to change is not run: its rounds are taken off the budget (wait_loop).
//
// A block that jumps back to its own start does so with its registers in place (loop_back), not through r[].
//
// Addresses that are not aligned are not looked for: MAME's behaviour there is the interpreter's alone.
#define _GNU_SOURCE
#include "dynarec.h"
#include <arm_neon.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

enum { CODE_SIZE = 16 << 20, MAX_LEN = 64, MAX_BLOCKS = 65536, FAST_BITS = 13, FAST = 1 << FAST_BITS, FOLD = 11, HASH = 16384, GUARD = 0x10000, SLACK = 0x7000 };
enum { R12 = 12, LR = 14, PC = 15, BUD = 9, ST = 11 };
enum { AND, EOR, SUB, RSB, ADD, ADC, SBC, RSC, TST, TEQ, CMP, CMN, ORR, MOV, BIC, MVN };
enum { LSL, LSR, ASR, ROR };
enum { C_EQ, C_NE, C_CS, C_CC, C_MI, C_PL, C_VS, C_VC, C_HI, C_LS, C_GE, C_LT, C_GT, C_LE, C_AL };
#define OFF(f) ((int)offsetof(mips_t, f) + 0 * (int)sizeof(char[offsetof(mips_t, f) < 4096 ? 1 : -1]))   // a load's reach
#define KSEG0 0x80000000u

dyn_stats_t dyn_stats; bool dyn_dump;

typedef struct { uint32_t pc, next; uint32_t *entry, *end, *out, *back; uint16_t len; uint8_t wait; bool dead, wide, off; } block_t;   // off: for Status.FR clear; len: what it takes of the budget; wait: of one round, if it is a wait loop
typedef struct { uint32_t *site, target, next; bool wide, off; } link_t;

static uint32_t *code, *cp, *cold, *code_start, *cold_start, *leave, *dispatch, *dispatch_wide, *widened, *load, *store, *store_word;
static block_t *blocks; static uint32_t nblocks, hash[HASH];
enum { PARTS = 6 };
typedef struct { uint32_t pc; uint32_t n; } part_t; static part_t (*parts)[PARTS];      // where a block's instructions are, as it goes on through jumps; n 0: no more
static uint32_t followed[HASH];                         // jump targets that a block has gone on to
static link_t *links; static uint32_t nlinks, caplinks, link_hash[HASH];     // jumps waiting for their target
static block_t *fast_block[4 * FAST];                   // the block of an entry of fast
static struct { uint32_t pc; uint32_t *entry; } fast[4 * FAST] __attribute__((aligned(32)));      // for jumps to a register: narrow blocks, then wide ones; the same for Status.FR clear. An address is in its slot or in the one beside it
static inline uint32_t slot_of(uint32_t pc, bool wide, bool off) { return ((pc ^ pc >> FOLD) >> 2 & (FAST - 1)) + (wide ? FAST : 0) + (off ? 2 * FAST : 0); }      // as dispatch does
static uint32_t nobody(uint32_t k) { return k & (FAST - 2) ? 0 : 8; }                  // for an empty entry: an address that is never looked for there
static block_t *fast_find(uint32_t pc, uint32_t k) { return fast[k].pc == pc ? fast_block[k] : fast[k ^ 1].pc == pc ? fast_block[k ^ 1] : 0; }
static void fast_put(uint32_t pc, uint32_t k, block_t *b, uint32_t *entry) {            // what was in the slot goes to the one beside it
    if (fast[k].pc == pc || fast[k ^ 1].pc == pc) return;
    if (fast[k].pc != nobody(k)) { fast[k ^ 1] = fast[k]; fast_block[k ^ 1] = fast_block[k]; }
    fast[k].pc = pc; fast[k].entry = entry; fast_block[k] = b;
}
static void fast_clear(void) { for (uint32_t k = 0; k < 4 * FAST; k++) fast[k].pc = nobody(k); }
static uint8_t page_state[MIPS_RAM_SIZE >> 12];         // 0 plain, 1 translated and protected
static uint8_t page_hits[MIPS_RAM_SIZE >> 12];          // writes to it while translated
static uint8_t hinted[(MIPS_RAM_SIZE + MIPS_BIOS_SIZE) >> 5];      // a bit an instruction, of RAM and then of the BIOS: its base has not been RAM
static inline uint32_t hint_at(uint32_t phys) { return phys - 0x1fc00000 < MIPS_BIOS_SIZE ? phys - 0x1fc00000 + MIPS_RAM_SIZE : phys < MIPS_RAM_SIZE ? phys : ~0u; }
static bool fpu_off;                                    // Status.FR is clear
static void (*enter)(mips_t *, uint32_t *);

// ---------------------------------------------------------------------------------------------- encoding
static bool r0_on; static uint32_t r0_is;               // r0 has this constant, from an access to a fixed address
static bool sets_r0(uint32_t i) {                       // may it change r0? Of the instructions made here
    if ((i & 0x0e000000) == 0x0a000000) return i >> 24 & 1;                                     // bl
    if ((i & 0x0e000000) == 0x08000000) return i >> 20 & 1;                                     // ldm
    if ((i & 0x0f000000) == 0x0d000000 || ((i & 0x0f000000) == 0x0e000000 && !(i & 0x10))) return false;    // VFP, but for moves
    if ((i & 0x0ffffff0) == 0x012fff30) return true;                                            // blx
    if (i >> 12 & 15) return (i & 0x0ff00000) == 0x0c500000 && !(i >> 16 & 15);                 // vmov to two
    if ((i & 0x0c100000) == 0x04000000 && (i & 0x02000010) != 0x02000010) return false;         // str, strb
    if ((i & 0x0e100090) == 0x00000090 && (i & 0x60)) return false;                             // strh
    return (i & 0x0d900000) != 0x01100000 || (i & 0x02000090) == 0x90;                          // but tst, teq, cmp, cmn
}
static inline void w(uint32_t i) { *cp++ = i; if (r0_on && sets_r0(i)) r0_on = false; }
static int flag_of, flag_c;                             // the flags still say if this register, 0 or 1, is 1: by this condition. 0 none
static int enc(uint32_t v) {
    for (int r = 0; r < 16; r++) { uint32_t x = r ? v << (2 * r) | v >> (32 - 2 * r) : v; if (x < 256) return r << 8 | (int)x; }
    return -1;
}
static void dpr(int c, int op, int s, int rd, int rn, int rm, int sh, int n) {
    if (s) flag_of = 0;
    w((uint32_t)c << 28 | (uint32_t)op << 21 | (uint32_t)s << 20 | (uint32_t)rn << 16 | (uint32_t)rd << 12 | (uint32_t)(n & 31) << 7 | (uint32_t)sh << 5 | (uint32_t)rm);
}
static void dps(int op, int s, int rd, int rn, int rm, int sh, int rs) {        // shifted by a register
    if (s) flag_of = 0;
    w(0xe0000010u | (uint32_t)op << 21 | (uint32_t)s << 20 | (uint32_t)rn << 16 | (uint32_t)rd << 12 | (uint32_t)rs << 8 | (uint32_t)sh << 5 | (uint32_t)rm);
}
static void dpi(int c, int op, int s, int rd, int rn, int imm) {
    if (s) flag_of = 0;
    w((uint32_t)c << 28 | 0x02000000u | (uint32_t)op << 21 | (uint32_t)s << 20 | (uint32_t)rn << 16 | (uint32_t)rd << 12 | (uint32_t)imm);
}
static void op3(int op, int s, int rd, int rn, int rm) { dpr(C_AL, op, s, rd, rn, rm, LSL, 0); }
static void movr(int rd, int rm) { if (rd != rm) op3(MOV, 0, rd, 0, rm); }
static void movs(int rd, int rm, int sh, int n) { if (n) dpr(C_AL, MOV, 0, rd, 0, rm, sh, n); else movr(rd, rm); }
static void movi(int rd, uint32_t v) {
    int e;
    if ((e = enc(v)) >= 0) dpi(C_AL, MOV, 0, rd, 0, e);
    else if ((e = enc(~v)) >= 0) dpi(C_AL, MVN, 0, rd, 0, e);
    else {
        w(0xe3000000u | (v & 0xf000) << 4 | (uint32_t)rd << 12 | (v & 0xfff));
        if (v >> 16) w(0xe3400000u | (v >> 28) << 16 | (uint32_t)rd << 12 | (v >> 16 & 0xfff));
    }
}
// rd = rn op v; add and sub swap for a negated value, and and bic for an inverted one. Uses r12 if v needs a register.
static void opi(int op, int s, int rd, int rn, uint32_t v) {
    int e;
    static const uint8_t other[16] = { [ADD] = SUB, [SUB] = ADD, [CMP] = CMN, [AND] = BIC };
    if ((e = enc(v)) >= 0) { dpi(C_AL, op, s, rd, rn, e); return; }
    if ((op == ADD || op == SUB || op == CMP) && (e = enc(0u - v)) >= 0) { dpi(C_AL, other[op], s, rd, rn, e); return; }
    if (op == AND && !s && (e = enc(~v)) >= 0) { dpi(C_AL, BIC, 0, rd, rn, e); return; }
    if (op == ADD && !s) {                              // 16 bits: two immediates always do
        uint32_t u = (int32_t)v < 0 ? 0u - v : v;
        if (u < 0x10000) { op = (int32_t)v < 0 ? SUB : ADD; dpi(C_AL, op, 0, rd, rn, enc(u & 0xff00)); dpi(C_AL, op, 0, rd, rd, enc(u & 0xff)); return; }
    }
    movi(R12, v); op3(op, s, rd, rn, R12);
}
static void mem(uint32_t op, int rt, int rn, int off) {                         // word and byte: 12 bits of offset
    w(op | (off < 0 ? 0 : 1u << 23) | (uint32_t)rn << 16 | (uint32_t)rt << 12 | (uint32_t)(off < 0 ? -off : off));
}
static void memh(uint32_t op, int rt, int rn, int off) {                        // the others: 8 bits
    uint32_t u = (uint32_t)(off < 0 ? -off : off); w(op | (off < 0 ? 0 : 1u << 23) | (uint32_t)rn << 16 | (uint32_t)rt << 12 | (u & 0xf0) << 4 | (u & 15));
}
enum { LDR = 0xe5100000, STR = 0xe5000000, LDRB = 0xe5500000, STRB = 0xe5400000, LDRH = 0xe15000b0, STRH = 0xe14000b0, LDRSB = 0xe15000d0, LDRSH = 0xe15000f0 };
static void ldr(int rt, int off) { mem(LDR, rt, ST, off); }
static void str(int rt, int off) { mem(STR, rt, ST, off); }
static void branch(int c, uint32_t *to) { ptrdiff_t d = to - (cp + 2); w((uint32_t)c << 28 | 0x0a000000u | ((uint32_t)d & 0xffffff)); }
static void patch(uint32_t *site, uint32_t *to) { ptrdiff_t d = to - (site + 2); *site = (*site & 0xff000000u) | ((uint32_t)d & 0xffffff); }
static void bl(uint32_t *to) { w(0xeb000000u | ((uint32_t)(to - (cp + 2)) & 0xffffff)); }
static void call(uintptr_t f) { movi(R12, (uint32_t)f); w(0xe12fff30u | R12); }
static void mull(uint32_t op, int lo, int hi, int a, int b) { w(op | (uint32_t)hi << 16 | (uint32_t)lo << 12 | (uint32_t)b << 8 | (uint32_t)a); }
static void cache_clear(uint32_t *a, uint32_t *b) { __builtin___clear_cache((char *)a, (char *)b); }

// VFP. Registers are numbered as doubles; a single is the lower half, so only 0-15 can be one
static uint32_t vd(int d) { return (uint32_t)(d & 15) << 12 | (uint32_t)(d >> 4) << 22; }
static uint32_t vn(int d) { return (uint32_t)(d & 15) << 16 | (uint32_t)(d >> 4) << 7; }
static uint32_t vm(int d) { return (uint32_t)(d & 15) | (uint32_t)(d >> 4) << 5; }
enum { DBL = 0x100, VADD = 0xee300a00, VSUB = 0xee300a40, VMUL = 0xee200a00, VDIV = 0xee800a00, VSQRT = 0xeeb10ac0, VABS = 0xeeb00ac0, VMOV = 0xeeb00a40,
       VCMP = 0xeeb40a40, VCVT_DS = 0xeeb70ac0, VCVT_SD = 0xeeb70bc0, VCVT_SW = 0xeeb80ac0, VCVT_DW = 0xeeb80bc0,
       VCVTZ_WS = 0xeebd0ac0, VCVTR_WS = 0xeebd0a40, VCVTZ_WD = 0xeebd0bc0, VCVTR_WD = 0xeebd0b40, VLDR = 0xed900b00, VSTR = 0xed800b00 };
// the lower half's s register is twice the number: the encodings of single operands put the low bit, 0, where doubles have their top bit
static uint32_t sd(int d) { return (uint32_t)d << 12; }
static uint32_t sn(int d) { return (uint32_t)d << 16; }
static uint32_t sm(int d) { return (uint32_t)d; }
static void vmrs(void) { w(0xeef1fa10u); flag_of = 0; }
static void vget(int r, int d, int half) { w(0xee100b10u | (uint32_t)half << 21 | vn(d) | (uint32_t)r << 12); }     // a half to a core register
static void vput(int d, int half, int r) { w(0xee000b10u | (uint32_t)half << 21 | vn(d) | (uint32_t)r << 12); }

// --------------------------------------------------------------------------------------- translation state
enum { HI = 32, LO = 33, NREG = 34, UP = 34 };          // a value's number; UP + n is the upper half of n
#define BIT(n) (1ull << (n))
typedef struct {
    int8_t   host[2 * NREG];                            // value to host register, -1 none
    int8_t   val[16];
    int16_t  slack[NREG];                               // the value less this much is in RAM; -1 not known
    uint32_t k[NREG];
    uint64_t kon;                                       // the value is the constant k, sign-extended
    uint64_t dirty, updirty;                            // r[] does not have it; updirty, wide: sign or a host register, not in r[]
    uint64_t sign;
} regs_t;
typedef struct { enum { S_EXIT, S_MEM, S_STEP, S_WIDE, S_LEAVE } kind; uint32_t *site, *resume, pc; int done;
    uint8_t op, base, steps; bool grant, tried, r0; int8_t d; uint32_t imm, r0_is;          // r0: it has to have that constant again at resume
    regs_t g, after; } stub_t;

static regs_t g;
static uint32_t used[16], tick, pinned;
static stub_t stubs[MAX_LEN * 4]; static int nstubs;
static int blen;                                        // what the block takes of the budget; `done`: up to and with an instruction
static bool wide;                                       // the kind of block
static uint32_t cur_pc, cur_done, cur_more; static bool in_slot;  // the instruction being translated; its slot's branch comes before it. cur_more: what it takes over 1

static const uint8_t pool[9] = { 1, 2, 3, 4, 5, 6, 7, 8, 10 };

static void regs_clear(void) {
    memset(&g, 0, sizeof g); memset(g.host, -1, sizeof g.host); memset(g.val, -1, sizeof g.val); memset(g.slack, -1, sizeof g.slack);
    g.kon = 1; g.sign = wide ? 1 : BIT(NREG) - 1;
}
static void drop(int v) { int h = g.host[v]; if (h >= 0) { g.val[h] = -1; g.host[v] = -1; } }

static void spill(int h) {                              // the value in h leaves it
    int v = g.val[h]; if (v < 0) return;
    if (v >= UP) { int n = v - UP; if (g.updirty >> n & 1) { str(h, 8 * n + 4); g.updirty &= ~BIT(n); } }
    else if ((g.dirty >> v & 1) && !(g.kon >> v & 1)) { str(h, 8 * v); g.dirty &= ~BIT(v); }
    drop(v);
}
static int pin(int h) { used[h] = ++tick; pinned |= 1u << h; return h; }
static int grab(void) {                                 // a free host register
    int h = -1;
    for (int i = 0; i < 9; i++) {
        int r = pool[i];
        if (pinned >> r & 1) continue;
        if (g.val[r] < 0) { h = r; break; }
        if (h < 0 || used[r] < used[h]) h = r;
    }
    spill(h); return pin(h);
}
static bool isk(int n) { return g.kon >> n & 1; }
static bool sgn(int n) { return g.sign >> n & 1; }

static int src(int n) {                                 // the lower half in a register
    if (g.host[n] >= 0) return pin(g.host[n]);
    int h = grab(); if (isk(n)) movi(h, g.k[n]); else ldr(h, 8 * n);
    g.host[n] = (int8_t)h; g.val[h] = (int8_t)n; return h;
}
static int up(int n, int scratch) {                     // the upper half
    if (sgn(n)) { if (isk(n)) movi(scratch, (uint32_t)((int32_t)g.k[n] >> 31)); else movs(scratch, src(n), ASR, 31); return scratch; }
    if (g.host[UP + n] >= 0) return pin(g.host[UP + n]);
    int h = grab(); ldr(h, 8 * n + 4); g.host[UP + n] = (int8_t)h; g.val[h] = (int8_t)(UP + n); return h;
}
// A result is written in three steps: want() gives its host register, which until then holds the old value if any, so
// that an instruction that turns out to fault has changed nothing; then the code; then put().
static int want(int n) { return g.host[n] >= 0 ? pin(g.host[n]) : grab(); }
static void put(int n, int h) {
    if (n == flag_of) flag_of = 0;
    if (g.host[n] != h) { drop(n); g.host[n] = (int8_t)h; g.val[h] = (int8_t)n; }
    g.kon &= ~BIT(n); g.dirty |= BIT(n); g.slack[n] = -1;
}
static void put32(int n, int h) { put(n, h); drop(UP + n); g.sign |= BIT(n); g.updirty |= BIT(n); }
static void put64(int n, int h, int hh) {
    put(n, h); g.sign &= ~BIT(n); g.updirty |= BIT(n);
    if (g.host[UP + n] != hh) { drop(UP + n); g.host[UP + n] = (int8_t)hh; g.val[hh] = (int8_t)(UP + n); }
}
static void putk(int n, uint32_t v) {
    if (!n) return;
    if (n == flag_of) flag_of = 0;
    drop(n); drop(UP + n); g.kon |= BIT(n); g.k[n] = v; g.dirty |= BIT(n); g.sign |= BIT(n); g.updirty |= BIT(n); g.slack[n] = -1;
}

// ------------------------------------------------------------------------------------------------- leaving
static int peek(const regs_t *q, int n, int scratch) {  // the lower half outside the allocator
    if (q->host[n] >= 0) return q->host[n];
    if (q->kon >> n & 1) movi(scratch, q->k[n]); else ldr(scratch, 8 * n);
    return scratch;
}
static void flush_low(const regs_t *q) { for (int n = 1; n < NREG; n++) if (q->dirty >> n & 1) str(peek(q, n, R12), 8 * n); }
static void flush_up(const regs_t *q, bool all) {       // all: the registers that are `sign` too
    for (int n = 1; n < NREG; n++) {
        if (!(q->updirty >> n & 1)) continue;
        if (!(q->sign >> n & 1)) { if (q->host[UP + n] >= 0) str(q->host[UP + n], 8 * n + 4); }
        else if (all) { if (q->kon >> n & 1) movi(R12, (uint32_t)((int32_t)q->k[n] >> 31)); else movs(R12, peek(q, n, R12), ASR, 31); str(R12, 8 * n + 4); }
    }
}
static void give_back(int done) { if (blen != done) dpi(C_AL, ADD, 0, BUD, BUD, blen - done); }
// to dyn_run: every value to r[]. r0 is the pc
static void leave_state(const regs_t *q) {
    uint64_t sign = wide ? 0 : q->sign;
    flush_low(q); flush_up(q, wide);
    movi(R12, (uint32_t)sign); str(R12, OFF(sign)); movi(R12, (uint32_t)(sign >> 32)); str(R12, OFF(sign) + 4);
}
static stub_t *add_stub(int kind, uint32_t pc, int done) {
    stub_t *t = &stubs[nstubs++]; memset(t, 0, offsetof(stub_t, g));
    t->kind = kind; t->site = cp; t->pc = pc; t->done = done; t->g = g;
    return t;
}
// the state for the next block of this kind. A narrow one goes on only if every register is its lower half's sign
static void flush_exit(const regs_t *q, uint32_t pc, int done) {
    flush_low(q);
    if (wide) { flush_up(q, true); return; }
    bool any = false;
    for (int n = 1; n < NREG; n++) {
        if (q->sign >> n & 1) continue;
        int c = any ? C_EQ : C_AL, h = q->host[UP + n], l = q->host[n];
        if (h < 0) { h = R12; w(((uint32_t)c << 28) | 0x059b0000u | R12 << 12 | (uint32_t)(8 * n + 4)); }
        if (l < 0) { l = LR; w(((uint32_t)c << 28) | 0x059b0000u | LR << 12 | (uint32_t)(8 * n)); }
        dpr(c, CMP, 1, 0, h, l, ASR, 31); any = true;
    }
    if (any) { stub_t *t = add_stub(S_WIDE, pc, done); t->g = *q; branch(C_NE, cp); }
}

static block_t *find(uint32_t pc, bool wd) {
    for (uint32_t i = hash[pc >> 2 & (HASH - 1)]; i; i = blocks[i].next) if (blocks[i].pc == pc && blocks[i].wide == wd && blocks[i].off == fpu_off && !blocks[i].dead) return &blocks[i];
    return 0;
}
static void jump_to(uint32_t pc, int done) {            // the register state is already stored
    give_back(done);
    block_t *b = find(pc, wide); uint32_t *site = cp, *hot = 0;
    if (b) { branch(C_AL, b->entry); return; }
    if (cp < cold_start) { branch(C_AL, cold); hot = cp; cp = cold; }       // a branch, to be replaced when the target exists
    else w(0xe320f000u);
    movi(0, pc);
    dpi(C_AL, wide ? MOV : MVN, 0, R12, 0, 0); str(R12, OFF(sign)); str(R12, OFF(sign) + 4);
    branch(C_AL, wide ? dispatch_wide : leave);         // wide: the target may only ever be entered narrow, and then there is nothing to link to
    if (hot) { cold = cp; cp = hot; }
    if (nlinks >= caplinks) links = realloc(links, (caplinks = caplinks ? caplinks * 2 : 4096) * sizeof *links);
    uint32_t *h = &link_hash[pc >> 2 & (HASH - 1)];
    links[nlinks] = (link_t){ site, pc, *h, wide, fpu_off }; *h = nlinks++;
}
// the interpreter does `steps` instructions from pc
static void leave_step(const regs_t *q, uint32_t pc, int done, int steps) {
    leave_state(q); give_back(done);
    dpi(C_AL, MOV, 0, R12, 0, steps); str(R12, OFF(steps));
    movi(0, pc); branch(C_AL, leave);
}
static void leave_reg(int h, const regs_t *q) {         // to the address in h, or in s->cond if h is negative
    if (wide) { leave_state(q); if (h < 0) ldr(0, OFF(cond)); else movr(0, h); branch(C_AL, dispatch_wide); }
    else { if (h < 0) ldr(0, OFF(cond)); else movr(0, h); branch(C_AL, dispatch); }
}

// ----------------------------------------------------------------------------------------- classification
enum { K_NORMAL, K_COND, K_LIKELY, K_JUMP, K_SLOW, K_STATUS };       // K_STATUS: MTC0 to Status and ERET, the last of their block
#define RS(i) ((int)((i) >> 21 & 31))
#define RT(i) ((int)((i) >> 16 & 31))
#define RD(i) ((int)((i) >> 11 & 31))

static int classify(uint32_t i) {
    int op = i >> 26, rt = RT(i);
    switch (op) {
    case 0x00:
        switch (i & 63) {
        case 0x08: return K_JUMP;
        case 0x09: return RS(i) == RD(i) ? K_SLOW : K_JUMP;
        case 0x00: case 0x02: case 0x03: case 0x04: case 0x06: case 0x07: case 0x0f: case 0x10: case 0x11: case 0x12: case 0x13:
        case 0x18: case 0x19: case 0x1a: case 0x1b: case 0x1c: case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
        case 0x2a: case 0x2b: case 0x2c: case 0x2d: case 0x2e: case 0x2f: case 0x38: case 0x3a: case 0x3b: case 0x3c: case 0x3e: case 0x3f: return K_NORMAL;
        }
        return K_SLOW;
    case 0x01: return (rt & 0x0c) ? K_SLOW : (rt & 2) ? K_LIKELY : K_COND;
    case 0x02: case 0x03: return K_JUMP;
    case 0x04: return RS(i) == rt ? K_JUMP : K_COND;
    case 0x05: case 0x06: case 0x07: return K_COND;
    case 0x14: case 0x15: case 0x16: case 0x17: return K_LIKELY;
    case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f: case 0x18: case 0x19:
    case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: case 0x28: case 0x29: case 0x2b: case 0x2f: case 0x33: case 0x37: case 0x3f: return K_NORMAL;
    case 0x31: case 0x35: case 0x39: case 0x3d: return fpu_off ? K_SLOW : K_NORMAL;
    case 0x10: return RS(i) < 2 && (RD(i) == CP0_STATUS || RD(i) == CP0_CAUSE || RD(i) == CP0_EPC) ? K_NORMAL : (RS(i) == 4 || RS(i) == 5) && (RD(i) == CP0_STATUS || RD(i) == CP0_EPC) ? (RD(i) == CP0_EPC ? K_NORMAL : K_STATUS) : i == 0x42000018 ? K_STATUS : K_SLOW;
    case 0x11: {
        int f = RS(i), fn = i & 63;
        if (fpu_off) return K_SLOW;
        if (f == 0 || f == 1 || f == 4 || f == 5) return K_NORMAL;
        if (f == 2) return RD(i) == 31 ? K_NORMAL : K_SLOW;
        if (f == 8) return rt & 2 ? K_LIKELY : K_COND;
        if (f == 16 || f == 17) {
            return fn < 8 || fn == 0x0d || fn == 0x24 || fn >= 0x30 || fn == (f == 16 ? 0x21 : 0x20) ? K_NORMAL : K_SLOW;
        }
        return (f == 20 || f == 21) && (fn == 0x20 || fn == 0x21) ? K_NORMAL : K_SLOW;
    }
    }
    return K_SLOW;
}
// LDL LDR, SDL SDR, LWL LWR and SWL SWR that together move one word or doubleword
static bool pairs(uint32_t a, uint32_t b) {
    uint32_t o = a >> 26, p = b >> 26;
    if (!(o == 0x1a && p == 0x1b) && !(o == 0x2c && p == 0x2d) && !(o == 0x22 && p == 0x26) && !(o == 0x2a && p == 0x2e)) return false;
    return !((a ^ b) & 0x03ff0000) && ((b - a) & 0xffff) == (o == 0x1a || o == 0x2c ? 7u : 3u) && RT(a) && (o == 0x2c || o == 0x2a || RS(a) != RT(a));
}
// the same with a jump between, its second half in the slot, as memcpy ends: both halves can be done before the jump
static bool split(uint32_t a, uint32_t j, uint32_t b) {
    return classify(j) == K_JUMP && j >> 26 != 4 && pairs(a, b) && RT(a) != 31 && RS(a) != 31 && (j >> 26 || ((j & 63) == 8 && RS(j) != RT(a)));
}
static uint64_t writes(uint32_t i) {                    // of a K_NORMAL instruction, a bit a register; bit 63 the FP condition
    int op = i >> 26;
    if (op == 0) { int f = i & 63; return f == 0x11 || f == 0x13 || (f >= 0x18 && f < 0x1d) || f == 0x0f ? 0 : BIT(RD(i)); }
    if (op == 0x11) return RS(i) < 3 ? BIT(RT(i)) : RS(i) >= 16 && (i & 63) >= 0x30 ? BIT(63) : 0;
    if (op >= 0x28 || op == 0x2f || op == 0x33) return op == 0x37 ? BIT(RT(i)) : 0;
    return BIT(RT(i));
}
static uint64_t reads(uint32_t i) {                     // of a branch
    int op = i >> 26;
    if (op == 0x11) return BIT(63);
    return (op == 4 || op == 5 || op == 0x14 || op == 0x15 ? BIT(RT(i)) : 0) | BIT(RS(i));
}

// ---------------------------------------------------------------------------------------- loads and stores
static bool in_ram(uint32_t a) { return a - KSEG0 < MIPS_RAM_SIZE; }

typedef struct { int b, off; } ea_t;
static ea_t reach(int b, int off, bool half) {          // an offset the instruction can hold: halves and signed bytes have 8 bits, the others 12
    int max = half ? 255 : 4088, low = off & (half ? 0x7f : 0x7ff);
    if (off >= -max && off <= max) return (ea_t){ b, off };
    opi(ADD, 0, 0, b, (uint32_t)(off - low)); return (ea_t){ 0, low };
}

// A byte or half at b + imm: the words are in the host's order, so its place in the word is the other way round
static uint32_t turn(uint32_t op) { return op == 0x20 || op == 0x24 || op == 0x28 ? 3 : op == 0x21 || op == 0x25 || op == 0x29 ? 2 : 0; }
static ea_t reach_part(int b, uint32_t imm, uint32_t op) {
    if (imm & 3) { opi(ADD, 0, 0, b, imm); b = 0; }
    dpi(C_AL, EOR, 0, 0, b, (int)turn(op)); return reach(0, imm & 3 ? 0 : (int32_t)imm, op != 0x24 && op != 0x28);
}
static bool in_s(int f) { return f < 16 && f != 13 && f != 15; }                // a single that has a register of its own
static ea_t reach_vfp(int b, int off) {
    if (off >= -1020 && off <= 1020 && !(off & 3)) return (ea_t){ b, off };        // the base may be odd too
    int low = off & 0x3fc; opi(ADD, 0, 0, b, (uint32_t)(off - low)); return (ea_t){ 0, low };
}
static void vmem(bool st, int f, int rn, int off) { w((st ? 0xed000a00u : 0xed100a00u) | (off < 0 ? 0 : 1u << 23) | (uint32_t)rn << 16 | sd(f) | (uint32_t)(off < 0 ? -off : off) >> 2); }

static void fpr_put32(int f, int r) { if (f == 13 || f == 15) str(r, OFF(f) + 8 * f); else vput(f, 0, r); }
static void fpr_get32(int r, int f) { if (f == 13 || f == 15) ldr(r, OFF(f) + 8 * f); else vget(r, f, 0); }
static void fpr_put64(int f, int lo, int hi) {
    if (f == 13 || f == 15) { str(lo, OFF(f) + 8 * f); str(hi, OFF(f) + 8 * f + 4); }
    else w(0xec400b10u | (uint32_t)hi << 16 | (uint32_t)lo << 12 | vm(f));
}
static void fpr_get64(int lo, int hi, int f) {
    if (f == 13 || f == 15) { ldr(lo, OFF(f) + 8 * f); ldr(hi, OFF(f) + 8 * f + 4); }
    else w(0xec500b10u | (uint32_t)hi << 16 | (uint32_t)lo << 12 | vm(f));
}

// the page's entry in direct_rd or direct_wr to r12, for the address in a. Z: it has none. Uses lr
static void direct_entry(bool st, int a) {
    ldr(LR, st ? OFF(direct_wr) : OFF(direct_rd)); movs(R12, a, LSR, 12); w(0xe79ec10cu);        // ldr r12, [lr, r12, lsl #2]
    dpi(C_AL, CMP, 1, 0, R12, 0);
}
static bool has_direct(uint32_t op) { return op == 0x20 || op == 0x21 || op == 0x23 || op == 0x24 || op == 0x25 || op == 0x28 || op == 0x29 || op == 0x2b || op == 0x31 || op == 0x37 || op == 0x39 || op == 0x3f; }
static int peek(const regs_t *q, int n, int scratch);
// the access itself, at the address in a plus r12. A store uses r0
static void at_host(uint32_t op, int rt, int a, const regs_t *q, const regs_t *after, bool tiles) {
    if (op < 0x28 || op == 0x31 || op == 0x37) {
        int h = op == 0x31 || !rt ? R12 : after->host[rt]; uint32_t rr = (uint32_t)h << 12 | (uint32_t)(turn(op) ? LR : a);       // from [r12, a]
        if (turn(op)) dpi(C_AL, EOR, 0, LR, a, (int)turn(op));
        if (op == 0x31 && in_s(rt)) { op3(ADD, 0, R12, R12, a); vmem(false, rt, R12, 0); return; }
        switch (op) {
        case 0x20: w(0xe19c00d0u | rr); break;
        case 0x24: w(0xe7dc0000u | rr); break;
        case 0x21: w(0xe19c00f0u | rr); break;
        case 0x25: w(0xe19c00b0u | rr); break;
        case 0x37: if (rt) { int u = after->host[UP + rt]; w(0xe7bc0000u | (uint32_t)u << 12 | (uint32_t)a); mem(LDR, h, R12, 4); } break;       // ldr u, [r12, a]!
        default:   w(0xe79c0000u | rr);
        }
        if (op == 0x31) fpr_put32(rt, R12);
        return;
    }
    op3(ADD, 0, 0, a, R12); if (turn(op)) dpi(C_AL, EOR, 0, 0, 0, (int)turn(op));
    if (op == 0x39) { if (in_s(rt)) vmem(true, rt, 0, 0); else { fpr_get32(R12, rt); mem(STR, R12, 0, 0); } }
    else {
        int d = peek(q, rt, LR), at = 0;
        if (op == 0x3f) {
            if (q->sign >> rt & 1) movs(R12, d, ASR, 31); else if (q->host[UP + rt] >= 0) movr(R12, q->host[UP + rt]); else ldr(R12, 8 * rt + 4);
            mem(STR, R12, 0, 0); at = 4;
        }
        if (op == 0x28) mem(STRB, d, 0, 0); else if (op == 0x29) memh(STRH, d, 0, 0); else mem(STR, d, 0, at);
    }
    if (tiles) { ldr(LR, OFF(mark)); dpi(C_AL, MOV, 0, R12, 0, 1); w(0xe7cec320u); }       // strb r12, [lr, r0, lsr #6]
}

// op: the MIPS opcode, or a pair's first one
static void memory(uint32_t op, int rs, int rt, uint32_t imm, int steps) {      // steps: what the interpreter does if a pair fails
    bool st = op >= 0x28 && op != 0x31 && op != 0x35 && op != 0x37, fp = op == 0x31 || op == 0x35 || op == 0x39 || op == 0x3d;
    bool pair = op == 0x1a || op == 0x2c || op == 0x22 || op == 0x2a, two = op == 0x37 || op == 0x3f || op == 0x35 || op == 0x3d || op == 0x1a || op == 0x2c;
    uint32_t phys = hint_at(cur_pc & 0x1fffffff); bool hint = phys != ~0u && (hinted[phys >> 5] >> (phys >> 2 & 7) & 1);
    bool konst = isk(rs), direct = konst && in_ram(g.k[rs] + imm) && in_ram(g.k[rs] + imm + 7) && !((pair || fp) && (g.k[rs] + imm) & 3);
    int b = -1, d = -1, h = -1, hh = -1, at = -1;     // at: the address, if it is looked up here

    if (!konst) b = src(rs);
    if (st && !fp && !isk(rt)) d = src(rt);
    if (st && !fp && two && !sgn(rt)) hh = up(rt, 0);
    if (!st && !fp && rt) { h = want(rt); if (two) hh = want(UP + rt); }

    stub_t *t = 0;
    if (!direct && !(b >= 0 && g.slack[rs] >= 0)) {
        if (b >= 0 && hint && has_direct(op)) { at = b; if (imm) { opi(ADD, 0, 0, b, imm); at = 0; } direct_entry(st, at); }        // another memory's, by experience
        else if (b >= 0) dpi(C_AL, CMN, 1, 0, b, enc(0x7f000000));              // signed: 0x80000000 is the least, 0x81000000 is out
        t = add_stub(S_MEM, cur_pc, (int)cur_done);
        t->op = (uint8_t)op; t->base = (uint8_t)rs; t->imm = imm; t->steps = (uint8_t)(pair ? steps : in_slot ? 2 : 1); t->d = (int8_t)rt; t->resume = 0;
        t->tried = at >= 0; branch(at >= 0 ? C_EQ : b >= 0 ? C_GE : C_AL, cp);
        t->grant = b >= 0 && !in_slot && !hint && (!pair || op == 0x2c);
    }
    stub_t *u = 0; bool summed = pair && b >= 0 && imm;
    if (pair && b >= 0) {                               // of unaligned pairs, those at a word's start are done here: nearly all
        if (imm) opi(ADD, 0, 0, b, imm);
        dpi(C_AL, TST, 1, 0, imm ? 0 : b, 3); u = add_stub(S_MEM, cur_pc, (int)cur_done);
        u->op = (uint8_t)op; u->base = (uint8_t)rs; u->imm = imm; u->steps = (uint8_t)steps; u->d = (int8_t)rt; u->resume = 0; branch(C_NE, cp);
    }
    if (h >= 0) { if (two) put64(rt, h, hh); else put32(rt, h); }
    if (t) t->after = g;
    if (u) u->after = g;

    if (at >= 0) at_host(op, rt, at, &g, &g, true);
    else if (b >= 0 || direct) {
        ea_t e;
        if (direct) {
            uint32_t a = (g.k[rs] + imm) ^ turn(op); int most = turn(op) && op != 0x24 && op != 0x28 ? 255 : fp ? 1016 : 4088;
            if (!r0_on || (int32_t)(a - r0_is) > most || (int32_t)(a - r0_is) < -most) { movi(0, a & ~0xffu); r0_on = true; r0_is = a & ~0xffu; }
            e = (ea_t){ 0, (int32_t)(a - r0_is) };
        }
        else if (summed) e = (ea_t){ 0, 0 }; else if (turn(op)) e = reach_part(b, imm, op); else if ((op == 0x31 || op == 0x39) && in_s(rt)) e = reach_vfp(b, (int32_t)imm); else e = reach(b, (int32_t)imm, false);
        if (!st) {
            int r = fp || !rt ? R12 : h, rr = fp ? LR : hh;
            if (op == 0x31 && in_s(rt)) vmem(false, rt, e.b, e.off); else switch (op) {
            case 0x20: memh(LDRSB, r, e.b, e.off); break;
            case 0x24: mem(LDRB, r, e.b, e.off); break;
            case 0x21: memh(LDRSH, r, e.b, e.off); break;
            case 0x25: memh(LDRH, r, e.b, e.off); break;
            case 0x23: case 0x31: case 0x22: mem(LDR, r, e.b, e.off); break;
            default:                                    // the upper half first: r may be the base
                if (!fp && !rt) { mem(LDR, R12, e.b, e.off); break; }
                mem(LDR, rr, e.b, e.off); mem(LDR, r, e.b, e.off + 4);
            }
            if (op == 0x31) { if (!in_s(rt)) fpr_put32(rt, R12); } else if (op == 0x35) fpr_put64(rt, R12, LR);
        } else if (fp) {
            if (two) { fpr_get64(R12, LR, rt); mem(STR, LR, e.b, e.off); mem(STR, R12, e.b, e.off + 4); }
            else if (in_s(rt)) vmem(true, rt, e.b, e.off); else { fpr_get32(R12, rt); mem(STR, R12, e.b, e.off); }
        } else {
            uint32_t k = g.k[rt];
            if (two) {
                int x = hh >= 0 ? hh : R12; if (hh < 0) { if (d < 0) movi(R12, (uint32_t)((int32_t)k >> 31)); else movs(R12, d, ASR, 31); }
                mem(STR, x, e.b, e.off); e.off += 4;
            }
            if (op == 0x28) { if (d < 0) { movi(R12, k & 0xff); mem(STRB, R12, e.b, e.off); } else mem(STRB, d, e.b, e.off); }
            else if (op == 0x29) { if (d < 0) { movi(R12, k & 0xffff); d = R12; } memh(STRH, d, e.b, e.off); }
            else { if (d < 0) { movi(R12, k); d = R12; } mem(STR, d, e.b, e.off); }
        }
    }
    if (u) { u->resume = cp; flag_of = 0; u->r0 = r0_on; u->r0_is = r0_is; }
    if (t) { t->resume = cp; flag_of = 0; t->r0 = r0_on; t->r0_is = r0_is; if ((t->grant || (pair && b >= 0 && op != 0x2c)) && !(rs == rt && !st && !fp)) g.slack[rs] = 0; }      // the other pairs do not come back if they fail
}

// what failed the compare: a device, or an address without a translation
static void resume(const stub_t *t) { if (t->r0) movi(0, t->r0_is); branch(C_AL, t->resume); }
static void emit_mem(stub_t *t) {
    const regs_t *q = &t->g; uint32_t op = t->op; int rt = t->d;
    bool st = op >= 0x28 && op != 0x31 && op != 0x35 && op != 0x37;
    int before = t->done - 1;
    if (op == 0x1a || op == 0x22 || op == 0x2a || (op == 0x2c && t->grant)) {
        if (op == 0x2c) { movi(R12, t->pc); str(R12, OFF(hint)); }
        leave_step(q, t->pc, before, t->steps); return;
    }
    if (q->kon >> t->base & 1) movi(0, q->k[t->base] + t->imm); else if (t->imm) opi(ADD, 0, 0, q->host[t->base], t->imm); else movr(0, q->host[t->base]);
    uint32_t *hot = 0;
    if (t->tried) {                                     // RAM after all, where the host address is the MIPS one
        dpi(C_AL, CMN, 1, 0, 0, enc(0x7f000000)); uint32_t *no = cp; branch(C_GE, cp);
        dpi(C_AL, MOV, 0, R12, 0, 0); at_host(op, rt, 0, q, &t->after, false); resume(t);
        patch(no, cp);
    } else if (!t->grant && has_direct(op)) {           // ROM or tile memory
        direct_entry(st, 0); uint32_t *no = cp; branch(C_EQ, cp);
        at_host(op, rt, 0, q, &t->after, true);
        resume(t);
        if (cp < cold_start) { hot = cp; cp = cold; }                               // the rest is for the other chips
        patch(no, cp);
    }
    bool word = op == 0x2b || op == 0x39;               // the value goes in r12, not through tmp
    if (st && !word) {
        if (op == 0x3d) { fpr_get64(R12, LR, rt); str(R12, OFF(tmp)); str(LR, OFF(tmp) + 4); }
        else {
            str(peek(q, rt, R12), OFF(tmp));
            if (op == 0x3f || op == 0x2c) {
                if (!(q->sign >> rt & 1)) { int h = q->host[UP + rt]; if (h < 0) { h = R12; ldr(h, 8 * rt + 4); } str(h, OFF(tmp) + 4); }
                else { movs(R12, peek(q, rt, R12), ASR, 31); str(R12, OFF(tmp) + 4); }
            }
        }
    }
    if (word) { if (op == 0x39) fpr_get32(R12, rt); else movr(R12, peek(q, rt, R12)); }
    if (blen != t->done) dpi(C_AL, ADD, 0, LR, BUD, blen - t->done); else movr(LR, BUD);
    str(LR, OFF(budget));
    if (word) bl(store_word); else { movi(R12, op); bl(st ? store : load); }
    uint32_t *bad = cp; branch(C_EQ, cp);
    ldr(BUD, OFF(budget)); if (blen != t->done) dpi(C_AL, SUB, 0, BUD, BUD, blen - t->done);
    if (!st) {
        if (op == 0x31) { ldr(R12, OFF(tmp)); fpr_put32(rt, R12); }
        else if (op == 0x35) { ldr(R12, OFF(tmp)); ldr(LR, OFF(tmp) + 4); fpr_put64(rt, R12, LR); }
        else if (rt) { ldr(t->after.host[rt], OFF(tmp)); if (op == 0x37) ldr(t->after.host[UP + rt], OFF(tmp) + 4); }
    }
    if (t->grant) {                                     // the block went on as if the base were RAM
        movi(R12, t->pc); str(R12, OFF(hint));
        leave_state(&t->after); give_back(t->done); movi(0, t->pc + 4); branch(C_AL, leave);
    } else resume(t);
    patch(bad, cp);
    if (op == 0x2c) leave_step(q, t->pc, before, t->steps); else if (t->steps == 2) leave_step(q, t->pc - 4, before - 1, 2); else leave_step(q, t->pc, before, 1);
    if (hot) { cold = cp; cp = hot; }
}

// --------------------------------------------------------------------------------------------- arithmetic
static void set(int n, int h) { put32(n, h); }          // h from want(n)

static void add32(int d, int a, int b, bool sub) {      // d = a + b or a - b
    if (!d) return;
    if (isk(a) && isk(b)) { putk(d, sub ? g.k[a] - g.k[b] : g.k[a] + g.k[b]); return; }
    if (isk(b) || (isk(a) && !sub)) {
        if (isk(a)) { int t = a; a = b; b = t; }
        uint32_t v = sub ? 0u - g.k[b] : g.k[b]; int x = src(a), sl = g.slack[a], h = want(d);
        if (v) opi(ADD, 0, h, x, v); else movr(h, x);
        set(d, h);
        uint32_t m = (int32_t)v < 0 ? 0u - v : v; if (sl >= 0 && m < SLACK && sl + (int)m <= SLACK) g.slack[d] = (int16_t)(sl + (int)m);
        return;
    }
    if (isk(a)) { int y = src(b), h = want(d); if (enc(g.k[a]) >= 0) dpi(C_AL, RSB, 0, h, y, enc(g.k[a])); else { movi(R12, g.k[a]); op3(SUB, 0, h, R12, y); } set(d, h); return; }
    int x = src(a), y = src(b), h = want(d); op3(sub ? SUB : ADD, 0, h, x, y); set(d, h);
}
static void add64(int d, int a, int b, bool sub) {
    if (!d) return;
    if (isk(b) && !g.k[b] && sgn(a)) {                  // a move
        if (isk(a)) { putk(d, g.k[a]); return; }
        int x = src(a), sl = g.slack[a], h = want(d); movr(h, x); set(d, h); g.slack[d] = (int16_t)sl; return;
    }
    int x = src(a), y = src(b), xh = up(a, LR), yh = up(b, R12);
    int h = want(d), hh = want(UP + d), t = h == xh || h == yh ? 0 : h;     // the low half waits in r0 if h is an operand of the high one
    op3(sub ? SUB : ADD, 1, t, x, y); op3(sub ? SBC : ADC, 0, hh, xh, yh); if (t != h) movr(h, t); put64(d, h, hh);
}
static void addi64(int d, int a, uint32_t v) {
    if (!d) return;
    if (!v && sgn(a)) { add64(d, a, 0, false); return; }
    int x = src(a), xh = up(a, LR), h = want(d), hh = want(UP + d);
    movi(R12, v); op3(ADD, 1, 0, x, R12); dpi(C_AL, (int32_t)v < 0 ? SBC : ADC, 0, hh, xh, 0); movr(h, 0); put64(d, h, hh);
}
static uint32_t lop(int op, uint32_t a, uint32_t b) { return op == AND ? a & b : op == ORR ? a | b : op == EOR ? a ^ b : ~(a | b); }
static void logic(int op, int d, int a, int b) {        // MVN: nor
    if (!d) return;
    if (isk(a) && isk(b)) { putk(d, lop(op, g.k[a], g.k[b])); return; }
    if (isk(a)) { int t = a; a = b; b = t; }
    if (op == ORR && isk(b) && !g.k[b]) { add64(d, a, b, false); return; }
    if (sgn(a) && sgn(b)) {
        int x = src(a), h;
        if (isk(b)) { h = want(d); if (op == MVN) { if (g.k[b]) { opi(ORR, 0, h, x, g.k[b]); x = h; } op3(MVN, 0, h, 0, x); } else opi(op, 0, h, x, g.k[b]); }
        else { int y = src(b); h = want(d); if (op == MVN) { op3(ORR, 0, h, x, y); op3(MVN, 0, h, 0, h); } else op3(op, 0, h, x, y); }
        set(d, h); return;
    }
    int x = src(a), y = src(b), xh = up(a, LR), yh = up(b, R12), h = want(d), hh = want(UP + d);
    op3(op == MVN ? ORR : op, 0, 0, x, y); op3(op == MVN ? ORR : op, 0, hh, xh, yh);
    if (op == MVN) { op3(MVN, 0, h, 0, 0); op3(MVN, 0, hh, 0, hh); } else movr(h, 0);
    put64(d, h, hh);
}
static void logici(int op, int d, int a, uint32_t v) {  // v has 16 bits
    if (!d) return;
    if (isk(a)) { putk(d, lop(op, g.k[a], v)); return; }
    int x = src(a);
    if (op == AND || sgn(a)) { int h = want(d); if (v || op == AND) opi(op, 0, h, x, v); else movr(h, x); set(d, h); return; }
    int xh = up(a, LR), h = want(d), hh = want(UP + d); if (v) opi(op, 0, h, x, v); else movr(h, x); movr(hh, xh); put64(d, h, hh);
}
static void bool_result(int d, int c) {                 // d = the condition. The flags are set, and want() may only store and load
    int h = want(d); dpi(C_AL, MOV, 0, h, 0, 0); dpi(c, MOV, 0, h, 0, 1); set(d, h); flag_of = d; flag_c = c;
}
static void less(int d, int a, int b, bool uns) {
    if (!d) return;
    int c = uns ? C_CC : C_LT;
    if (sgn(a) && sgn(b)) { int x = src(a); if (isk(b)) opi(CMP, 1, 0, x, g.k[b]); else { int y = src(b); op3(CMP, 1, 0, x, y); } bool_result(d, c); return; }
    int x = src(a), y = src(b), xh = up(a, LR), yh = up(b, R12); op3(CMP, 1, 0, x, y); op3(SBC, 1, 0, xh, yh); bool_result(d, c);
}
static void lessi(int d, int a, uint32_t v, bool uns) {
    if (!d) return;
    int x = src(a);
    if (sgn(a)) opi(CMP, 1, 0, x, v);
    else { int xh = up(a, LR); movi(R12, v); op3(CMP, 1, 0, x, R12); dpi(C_AL, (int32_t)v < 0 ? ADC : SBC, 1, 0, xh, 0); }     // less -1 with a borrow is the same as plus 0 with a carry
    bool_result(d, uns ? C_CC : C_LT);
}
static void shift(int d, int b, int sh, int n) {
    if (!d) return;
    if (isk(b)) { uint32_t k = g.k[b]; putk(d, sh == LSL ? k << n : sh == LSR ? k >> n : (uint32_t)((int32_t)k >> n)); return; }
    int x = src(b), h = want(d); movs(h, x, sh, n); set(d, h);
}
static void shiftv(int d, int b, int a, int sh) {
    if (!d) return;
    int x = src(b), y = src(a), h = want(d); dpi(C_AL, AND, 0, R12, y, 31); dps(MOV, 0, h, 0, x, sh, R12); set(d, h);
}
static void shift64(int d, int b, int sh, int n) {
    if (!d) return;
    int x = src(b), h, hh;
    if (n >= 32) {
        n -= 32;
        if (sh == LSL) { h = want(d); hh = want(UP + d); movs(hh, x, LSL, n); dpi(C_AL, MOV, 0, h, 0, 0); put64(d, h, hh); }
        else {
            int xh = up(b, R12);
            if (sh == ASR) { h = want(d); movs(h, xh, ASR, n); set(d, h); return; }
            h = want(d); hh = want(UP + d); movs(h, xh, LSR, n); dpi(C_AL, MOV, 0, hh, 0, 0); put64(d, h, hh);
        }
        return;
    }
    int xh = up(b, R12); h = want(d); hh = want(UP + d);
    if (!n) { movr(0, x); movr(hh, xh); movr(h, 0); }
    else if (sh == LSL) { int t = hh == x ? 0 : hh; dpr(C_AL, MOV, 0, t, 0, xh, LSL, n); dpr(C_AL, ORR, 0, t, t, x, LSR, 32 - n); dpr(C_AL, MOV, 0, h, 0, x, LSL, n); if (t != hh) movr(hh, t); }
    else { int t = h == xh ? 0 : h; dpr(C_AL, MOV, 0, t, 0, x, LSR, n); dpr(C_AL, ORR, 0, t, t, xh, LSL, 32 - n); dpr(C_AL, MOV, 0, hh, 0, xh, sh, n); if (t != h) movr(h, t); }
    put64(d, h, hh);
}
static void move64(int d, int a) { if (d) add64(d, a, 0, false); }     // to and from HI and LO

static void dmult(int a, int b) {
    int x = src(a), y = src(b);
    if (!sgn(a) || !sgn(b)) {                           // a real 64-bit operand: the interpreter's
        int xh = up(a, LR), yh = up(b, R12); dpr(C_AL, CMP, 1, 0, xh, x, ASR, 31); dpr(C_EQ, CMP, 1, 0, yh, y, ASR, 31);
        stub_t *t = add_stub(S_STEP, cur_pc, (int)(cur_done - cur_more)); t->steps = in_slot ? 2 : 1; branch(C_NE, cp);
    }
    int l = want(LO), lh = want(UP + LO); mull(0xe0c00090u, l, lh, x, y); put64(LO, l, lh);
    int h = want(HI); movs(h, lh, ASR, 31); set(HI, h);
}
static void muldiv(uint32_t i) {
    int f = i & 63, x = src(RS(i)), y = src(RT(i)), l, h;
    if (f < 0x1a) { l = want(LO); h = want(HI); mull(f == 0x18 ? 0xe0c00090u : 0xe0800090u, l, h, x, y); set(LO, l); set(HI, h); return; }
    extern void __aeabi_idivmod(void), __aeabi_uidivmod(void);
    stub_t *t = 0;                                      // by zero: the interpreter
    dpi(C_AL, CMP, 1, 0, y, 0); t = add_stub(S_STEP, cur_pc, (int)(cur_done - cur_more)); t->steps = in_slot ? 2 : 1; branch(C_EQ, cp);
    l = want(LO); h = want(HI);
    w(0xe92d000eu | 1u << 12);                          // push {r1-r3, r12}
    movr(R12, y); movr(0, x); movr(1, R12); call(f == 0x1a ? (uintptr_t)__aeabi_idivmod : (uintptr_t)__aeabi_uidivmod);
    movr(LR, 1); w(0xe8bd000eu | 1u << 12);
    movr(l, 0); movr(h, LR); set(LO, l); set(HI, h);
}

// ---------------------------------------------------------------------------------------------------- FPU
// a double register that holds f; singles need one of 0-15
static int fsrc(int f, bool dbl, int scratch) {
    if (f == 13 || f == 15) { w(VLDR | (uint32_t)ST << 16 | vd(scratch) | (uint32_t)(OFF(f) + 8 * f) / 4); return scratch; }
    if (dbl || f < 16) return f;
    w(VMOV | DBL | vd(scratch) | vm(f)); return scratch;
}
static int fdst(int f, bool dbl) {                      // a single keeps the upper half, so it has to be there
    if (f != 13 && f != 15 && (dbl || f < 16)) return f;
    if (dbl) return 13;
    return fsrc(f, false, 13);
}
static void fdone(int f, int h) {
    if (h == f && f != 13 && f != 15) return;
    if (f == 13 || f == 15) w(VSTR | (uint32_t)ST << 16 | vd(h) | (uint32_t)(OFF(f) + 8 * f) / 4); else w(VMOV | DBL | vd(f) | vm(h));
}
static void fop(uint32_t op, bool dbl, int d, int n, int m) { w(dbl ? op | DBL | vd(d) | vn(n) | vm(m) : op | sd(d) | sn(n) | sm(m)); }

static void fpu(uint32_t i) {
    int fmt = RS(i), rt = RT(i), fs = RD(i), fd = i >> 6 & 31, fn = i & 63, h, hh, a, b; bool dbl = fmt == 17;
    switch (fmt) {
    case 0: if (rt) { h = want(rt); fpr_get32(h, fs); set(rt, h); } return;
    case 1: if (rt) { h = want(rt); hh = want(UP + rt); fpr_get64(h, hh, fs); put64(rt, h, hh); } return;
    case 2: if (rt) { h = want(rt); ldr(h, OFF(fcr31)); set(rt, h); } return;
    case 4: fpr_put32(fs, src(rt)); return;
    case 5: h = src(rt); hh = up(rt, R12); fpr_put64(fs, h, hh); return;
    case 21: {                                          // what does not fit in 32 bits: the interpreter's
        fpr_get64(R12, 0, fs); dpr(C_AL, CMP, 1, 0, 0, R12, ASR, 31);
        stub_t *t = add_stub(S_STEP, cur_pc, (int)cur_done); t->steps = in_slot ? 2 : 1; branch(C_NE, cp); }
        // fall through
    case 20: a = fsrc(fs, false, 15); if (fn == 0x20) { h = fdst(fd, false); w(VCVT_SW | sd(h) | sm(a)); } else { h = fdst(fd, true); w(VCVT_DW | vd(h) | sm(a)); } fdone(fd, h); return;
    }
    if (fn >= 0x30) {
        static const uint8_t cond[8] = { C_AL, C_VS, C_EQ, C_EQ, C_MI, C_LT, C_LS, C_LE };
        a = fsrc(fs, dbl, 15); b = fsrc(rt, dbl, 13);
        w(dbl ? VCMP | DBL | vd(a) | vm(b) : VCMP | sd(a) | sm(b)); vmrs();
        dpi(C_AL, MOV, 0, 0, 0, 0); if (fn & 7) dpi(cond[fn & 7], MOV, 0, 0, 0, 1);
        if ((fn & 7) == 3) dpi(C_VS, MOV, 0, 0, 0, 1);
        ldr(R12, OFF(fcr31)); w(0xe7c00010u | 23u << 16 | (uint32_t)R12 << 12 | 23u << 7); str(R12, OFF(fcr31)); return;
    }
    if (fn == 0x0d || fn == 0x24) {
        fpr_get64(R12, 0, fs); if (!dbl) movr(0, R12);
        // the magnitude's exponent: 2^31 and more, and what is not a number, are the interpreter's; for a double from 2^30, as 2^31 may be rounded to
        dpr(C_AL, MOV, 0, R12, 0, 0, LSL, 1); if (dbl) { movi(LR, 0x83a00000); op3(CMP, 1, 0, R12, LR); } else dpi(C_AL, CMP, 1, 0, R12, enc(0x9e000000));
        stub_t *t = add_stub(S_STEP, cur_pc, (int)cur_done); t->steps = in_slot ? 2 : 1; branch(C_CS, cp);
        a = fsrc(fs, dbl, 15); h = fdst(fd, false);
        w((dbl ? (fn == 0x24 ? VCVTR_WD : VCVTZ_WD) | vm(a) : (fn == 0x24 ? VCVTR_WS : VCVTZ_WS) | sm(a)) | sd(h)); fdone(fd, h); return;
    }
    switch (fn) {
    case 0: case 1: case 2: case 3: {
        static const uint32_t op[4] = { VADD, VSUB, VMUL, VDIV };
        if (fn == 3) {                                                  // by +0 may trap: the interpreter's. fatfurwa switches the trap on and off all the time
            if (dbl) { fpr_get64(R12, 0, rt); op3(ORR, 1, R12, R12, 0); } else { fpr_get32(R12, rt); dpi(C_AL, CMP, 1, 0, R12, 0); }
            stub_t *t = add_stub(S_STEP, cur_pc, (int)cur_done); t->steps = in_slot ? 2 : 1; branch(C_EQ, cp);
        }
        a = fsrc(fs, dbl, 15); b = rt == fs ? a : fsrc(rt, dbl, 13);
        if (b == 13 && !dbl && (fd == 13 || fd == 15 || fd > 15)) {     // the scratch for the old upper half is taken: the result goes through r0
            fop(op[fn], false, 13, a, b); vget(0, 13, 0); fpr_put32(fd, 0); return;
        }
        h = fdst(fd, dbl); fop(op[fn], dbl, h, a, b); fdone(fd, h); return; }
    case 4: a = fsrc(fs, dbl, 15); h = fdst(fd, dbl); fop(VSQRT, dbl, h, 0, a); fdone(fd, h); return;
    case 5: case 6:
        if (dbl) { a = fsrc(fs, true, 15); h = fdst(fd, true); fop(fn == 5 ? VABS : VMOV, true, h, 0, a); fdone(fd, h); return; }
        a = fsrc(fs, false, 15); h = fdst(fd, false); fop(fn == 5 ? VABS : VMOV, false, h, 0, a); fdone(fd, h); return;
    case 7:
        if (dbl) { fpr_get64(0, R12, fs); dpi(C_AL, EOR, 0, R12, R12, enc(KSEG0)); dpr(C_AL, ORR, 1, LR, 0, R12, LSL, 1); dpi(C_EQ, MOV, 0, R12, 0, enc(KSEG0)); fpr_put64(fd, 0, R12); }
        else { fpr_get32(0, fs); dpi(C_AL, EOR, 0, 0, 0, enc(KSEG0)); dpr(C_AL, MOV, 1, R12, 0, 0, LSL, 1); dpi(C_EQ, MOV, 0, 0, 0, enc(KSEG0)); fpr_put32(fd, 0); }
        return;
    case 0x20: a = fsrc(fs, true, 15); h = fdst(fd, false); w(VCVT_SD | sd(h) | vm(a)); fdone(fd, h); return;
    case 0x21: a = fsrc(fs, false, 15); h = fdst(fd, true); w(VCVT_DS | vd(h) | sm(a)); fdone(fd, h); return;
    }
}

static void normal(uint32_t i) {
    int op = i >> 26, s = RS(i), t = RT(i), d = RD(i), sa = i >> 6 & 31; uint32_t v = (uint32_t)(int16_t)i;
    switch (op) {
    case 0x08: case 0x09:
        if (!t) return;
        if (isk(s)) { putk(t, g.k[s] + v); return; }
        { int x = src(s), sl = g.slack[s], h = want(t); if (v) opi(ADD, 0, h, x, v); else movr(h, x); set(t, h);
          int m = (int32_t)v < 0 ? -(int32_t)v : (int32_t)v; if (sl >= 0 && sl + m <= SLACK) g.slack[t] = (int16_t)(sl + m); }
        return;
    case 0x10: if (s >= 4) str(src(t), OFF(cp0) + 4 * d); else if (t) { int h = want(t); ldr(h, OFF(cp0) + 4 * d); set(t, h); } return;                 // MFC0
    case 0x0a: case 0x0b: lessi(t, s, v, op & 1); return;
    case 0x0c: logici(AND, t, s, i & 0xffff); return;
    case 0x0d: logici(ORR, t, s, i & 0xffff); return;
    case 0x0e: logici(EOR, t, s, i & 0xffff); return;
    case 0x0f: putk(t, i << 16); return;
    case 0x18: case 0x19: addi64(t, s, v); return;
    case 0x11: fpu(i); return;
    case 0x2f: case 0x33: return;
    case 0x00: break;
    default: memory((uint32_t)op, s, t, v, 0); return;
    }
    switch (i & 63) {
    case 0x00: shift(d, t, LSL, sa); return;
    case 0x02: shift(d, t, LSR, sa); return;
    case 0x03: shift(d, t, ASR, sa); return;
    case 0x04: shiftv(d, t, s, LSL); return;
    case 0x06: shiftv(d, t, s, LSR); return;
    case 0x07: shiftv(d, t, s, ASR); return;
    case 0x10: move64(d, HI); return;
    case 0x11: move64(HI, s); return;
    case 0x12: move64(d, LO); return;
    case 0x13: move64(LO, s); return;
    case 0x18: case 0x19: case 0x1a: case 0x1b: muldiv(i); return;
    case 0x1c: dmult(s, t); return;
    case 0x20: case 0x21: add32(d, s, t, false); return;
    case 0x22: case 0x23: add32(d, s, t, true); return;
    case 0x24: logic(AND, d, s, t); return;
    case 0x25: logic(ORR, d, s, t); return;
    case 0x26: logic(EOR, d, s, t); return;
    case 0x27: logic(MVN, d, s, t); return;
    case 0x2a: less(d, s, t, false); return;
    case 0x2b: less(d, s, t, true); return;
    case 0x2c: case 0x2d: if (s && !t) add64(d, s, t, false); else add64(d, t, s, false); return;
    case 0x2e: case 0x2f: add64(d, s, t, true); return;
    case 0x38: shift64(d, t, LSL, sa); return;
    case 0x3a: shift64(d, t, LSR, sa); return;
    case 0x3b: shift64(d, t, ASR, sa); return;
    case 0x3c: shift64(d, t, LSL, sa + 32); return;
    case 0x3e: shift64(d, t, LSR, sa + 32); return;
    case 0x3f: shift64(d, t, ASR, sa + 32); return;
    }
}

// ------------------------------------------------------------------------------------------------ branches
static int cond(uint32_t i) {                           // sets the flags; the host condition for the branch being taken
    int op = i >> 26, a = RS(i), b = RT(i);
    if (op == 0x11) { ldr(0, OFF(fcr31)); dpi(C_AL, TST, 1, 0, 0, enc(1u << 23)); return b & 1 ? C_NE : C_EQ; }
    if (op == 1) { bool ge = b & 1; int x = sgn(a) ? src(a) : up(a, R12); dpi(C_AL, CMP, 1, 0, x, 0); return ge ? C_GE : C_LT; }
    if ((op & 3) < 2) {
        int c = op & 1 ? C_NE : C_EQ;
        if (isk(a)) { int t = a; a = b; b = t; }
        if (isk(b) && !g.k[b] && a && a == flag_of) return op & 1 ? flag_c : flag_c ^ 1;
        int x = src(a);
        if (sgn(a) && sgn(b)) { if (isk(b)) opi(CMP, 1, 0, x, g.k[b]); else { int y = src(b); op3(CMP, 1, 0, x, y); } return c; }
        int y = src(b), xh = up(a, LR), yh = up(b, R12); op3(CMP, 1, 0, x, y); dpr(C_EQ, CMP, 1, 0, xh, yh, LSL, 0); return c;
    }
    int x = src(a);
    if (sgn(a)) { dpi(C_AL, CMP, 1, 0, x, 0); return op & 1 ? C_GT : C_LE; }
    int xh = up(a, R12); dpi(C_AL, RSB, 1, 0, x, 0); dpi(C_AL, RSC, 1, 0, xh, 0); return op & 1 ? C_LT : C_GE;          // the sign of 0 - x
}

static void emit_stub(stub_t *t) {
    patch(t->site, cp);
    switch (t->kind) {
    case S_EXIT: {
        regs_t q = t->g; uint32_t pc = t->pc; int done = t->done;
        if (t->steps) { leave_state(&q); give_back(done); movi(R12, 1); str(R12, OFF(waiting)); movi(0, pc); branch(C_AL, leave); return; }
        flush_exit(&q, pc, done); jump_to(pc, done); return; }
    case S_MEM: emit_mem(t); return;
    case S_LEAVE: leave_state(&t->g); give_back(t->done); if (t->pc) movi(0, t->pc); else ldr(0, OFF(cond)); branch(C_AL, leave); return;
    case S_STEP: if (t->steps == 2) leave_step(&t->g, t->pc - 4, t->done - 2, 2); else leave_step(&t->g, t->pc, t->done - 1, 1); return;
    case S_WIDE:                                        // the lower halves are stored; pc 0: the address is in s->cond
        flush_up(&t->g, false);
        movi(R12, (uint32_t)t->g.sign); str(R12, OFF(sign)); movi(R12, (uint32_t)(t->g.sign >> 32)); str(R12, OFF(sign) + 4);
        give_back(t->done); if (t->pc) movi(0, t->pc); else ldr(0, OFF(cond)); branch(C_AL, widened); return;
    }
}

// ------------------------------------------------------------------------------------------------- blocks
static uint8_t *ram_host;
static void protect(uint32_t page, bool on) { page_state[page] = on; mprotect(ram_host + (page << 12), 4096, on ? PROT_READ : PROT_READ | PROT_WRITE); }

static void flush_all(void) {
    cp = code_start; cold = cold_start; nblocks = nlinks = 1; memset(hash, 0, sizeof hash); memset(link_hash, 0, sizeof link_hash); memset(followed, 0, sizeof followed); fast_clear();
    for (uint32_t p = 0; p < MIPS_RAM_SIZE >> 12; p++) if (page_state[p]) protect(p, false);
    dyn_stats.flushes++;
}

// A block that begins with a loop that waits for memory to change: it only loads, and a register it reads again after writing is a counter
// that nothing else in it reads. The length of a round, or 0
static int wait_loop(uint32_t pc, const uint32_t *in, const int *kind, int n) {
    int k = 0; uint32_t early = 0, late = 0, count = 0;     // read before being written; written; counters
    while (k < n && kind[k] == K_NORMAL) k++;
    if (k + 1 >= n || kind[k] != K_COND || in[k] >> 26 == 0x11 || pc + 4 * (uint32_t)k + 4 + ((uint32_t)(int16_t)in[k] << 2) != pc || (in[k] >> 26 == 1 && (RT(in[k]) & 16))) return 0;
    for (int j = 0; j < k + 2; j++) {
        uint32_t i = in[j], op = i >> 26, rd = 0, wr = 0;
        if (j == k) rd = (uint32_t)reads(i);
        else if (op == 9 && RS(i) == RT(i)) { if ((count | late) >> RS(i) & 1) return 0; count |= 1u << RS(i); continue; }
        else if ((op >= 8 && op < 16) || (op >= 0x20 && op < 0x26 && op != 0x22) || op == 0x37) { rd = 1u << RS(i); wr = 1u << RT(i); }
        else if (!op && ((i & 63) < 8 || (i & 63) >= 0x20) && (i & 63) != 0x0f) { rd = 1u << RS(i) | 1u << RT(i); wr = 1u << RD(i); }
        else return 0;
        early |= rd & ~late; late |= wr;
    }
    return (early & late & ~1u) || (count & (early | late)) ? 0 : k + 2;
}
// at the start of such a loop: does all whole rounds that the budget has. Loads from devices are not waited on, as those may answer with the time
static void wait(mips_t *s, const block_t *b) {
    int rounds = s->budget / b->wait;
    for (int j = 0; j < b->wait; j++) {
        uint32_t i = mips_fetch(s, b->pc + 4 * (uint32_t)j);
        if (i >> 26 >= 0x20) { uint32_t a = (uint32_t)s->r[RS(i)] + (uint32_t)(int16_t)i; if (a - KSEG0 >= MIPS_RAM_SIZE) return; }
    }
    for (int j = 0; j < b->wait; j++) {
        uint32_t i = mips_fetch(s, b->pc + 4 * (uint32_t)j);
        if (i >> 26 == 9 && RS(i) == RT(i) && RS(i)) s->r[RS(i)] = (uint64_t)(int32_t)((uint32_t)s->r[RS(i)] + (uint32_t)rounds * (uint32_t)(int16_t)i);
    }
    s->budget -= rounds * b->wait; dyn_stats.waited += (uint32_t)(rounds * b->wait);
}

// ---- a wait that is more than a loop of loads (dyn_idle)
uint32_t dyn_idle[4]; bool dyn_late;
static bool idles(uint32_t pc) { return pc && (pc == dyn_idle[0] || pc == dyn_idle[1] || pc == dyn_idle[2] || pc == dyn_idle[3]); }

// ---- a narrow block that jumps to its own start
static regs_t loop_g;                                   // the state there, on every round
static uint32_t *loop_at, *loop_site, *loop_out;        // the start of a round; its jump back; the jump out when the budget is short
static uint64_t uses(uint32_t i, uint64_t *wr) {        // the general registers, HI and LO of a K_NORMAL instruction or a branch
    int op = i >> 26, f = i & 63; uint64_t r = BIT(RS(i)), w1 = 0;
    if (op == 0) {
        r |= BIT(RT(i)); w1 = BIT(RD(i));
        if (f == 0x10) r = BIT(HI); else if (f == 0x12) r = BIT(LO); else if (f == 0x11) w1 = BIT(HI); else if (f == 0x13) w1 = BIT(LO); else if (f >= 0x18 && f < 0x1d) w1 = BIT(HI) | BIT(LO);
        else if (f == 8 || f == 0x0f) w1 = 0;
    }
    else if (op == 0x11) { r = RS(i) == 4 || RS(i) == 5 || RS(i) == 6 ? BIT(RT(i)) : 0; w1 = RS(i) < 3 ? BIT(RT(i)) : 0; }
    else if (op == 4 || op == 5 || op == 0x14 || op == 0x15 || op == 0x28 || op == 0x29 || op == 0x2b || op == 0x3f || op == 0x2c || op == 0x2d || op == 0x2a || op == 0x2e) r |= BIT(RT(i));
    else if (op == 1 || op == 6 || op == 7 || op == 0x16 || op == 0x17 || op == 0x31 || op == 0x35 || op == 0x39 || op == 0x3d || op == 0x2f || op == 0x33) ;
    else if (op == 0x0f) { r = 0; w1 = BIT(RT(i)); }
    else w1 = BIT(RT(i));
    *wr = w1 & ~1ull; return r & ~1ull;
}
// Interprets from such an address until it is back there with every register as before, but for counters: registers that nothing has read or written but an
// addition to themselves. If also nothing that was read, code included, has been written, then all further rounds do the same, and those that the budget
// has are left out. Any interrupt comes after the budget
enum { IDLE_LONGEST = 4096, IDLE_READS = 64, IDLE_STORES = 128, IDLE_LOADS = 512, IDLE_PASSES = 16, IDLE_TRIES = 3 };
static uint32_t idle_read[IDLE_READS], idle_mask[IDLE_READS], idle_value[IDLE_READS], nidle_read; static uint32_t (*idle_device)(mips_t *, uint32_t, uint32_t);
static uint32_t idle_record(mips_t *s, uint32_t a, uint32_t mask) {
    uint32_t v = idle_device(s, a, mask); if (nidle_read < IDLE_READS) { idle_read[nidle_read] = a; idle_mask[nidle_read] = mask; idle_value[nidle_read] = v; } nidle_read++; return v;
}
// The last such round is kept, with its state at every pass through the address, for the next run to begin with: the same registers at one of the passes and the same
// memory, code and devices make the same round. What it stores depends on them alone
static struct {
    uint32_t pc, passes, nload, nstore, tlb, load[IDLE_LOADS], store[IDLE_STORES], nread; int32_t took; uint64_t used, moved, was[IDLE_LOADS], hi[IDLE_PASSES], lo[IDLE_PASSES], mask[IDLE_STORES];   // mask: the bits that are stored
    uint32_t add[32], stored[IDLE_PASSES]; uint64_t r[IDLE_PASSES][32], value[IDLE_PASSES][IDLE_STORES]; int tries;
} idle_known;
static uint64_t *idle_at(uint32_t dword) { return (uint64_t *)(uintptr_t)(dword << 3); }        // RAM is at its kseg0 address
bool dyn_idle_check; static bool idle_wrong(mips_t *s);
// 1: the budget's whole rounds are left out, or it has none. 0: not at a pass with those registers. -1: another round
static int idle_again(mips_t *s) {
    uint32_t j = 0; uint64_t used = idle_known.used;
    if (idle_known.pc != s->pc || idle_known.tlb != s->tlb_changes) return -1;
    for (; j < idle_known.passes; j++) {
        uint64_t left = used; const uint64_t *r = idle_known.r[j]; if (s->hi != idle_known.hi[j] || s->lo != idle_known.lo[j]) continue;
        while (left && s->r[__builtin_ctzll(left)] == r[__builtin_ctzll(left)]) left &= left - 1;
        if (!left) break;
    }
    if (j == idle_known.passes) return 0;
    for (uint32_t k = 0; k < idle_known.nload; k++) if (*idle_at(idle_known.load[k]) != idle_known.was[k]) return -1;
    if (idle_known.nread && !(s->same_reads && s->same_reads(s, idle_read, idle_mask, idle_value, idle_known.nread))) return -1;
    uint32_t times = s->budget > 0 ? (uint32_t)(s->budget / idle_known.took) : 0; if (!times) return 1;
    if (dyn_idle_check && idle_wrong(s)) { s->stop = "a known wait went another way"; return 1; }
    for (uint32_t k = 0; k < idle_known.nstore; k++) {
        uint64_t *at = idle_at(idle_known.store[k]), v = *at ^ ((*at ^ idle_known.value[k < idle_known.stored[j] ? j : 0][k]) & idle_known.mask[k]); if (*at != v) *at = v;
    }
    for (uint64_t m = idle_known.moved; m; m &= m - 1) { int v = __builtin_ctzll(m); s->r[v] = (uint64_t)(int32_t)((uint32_t)s->r[v] + times * idle_known.add[v]); }
    s->budget -= (int32_t)times * idle_known.took; dyn_stats.waited += times * (uint32_t)idle_known.took; dyn_stats.idles++; return 1;
}
static bool idle_rounds(mips_t *s) {
    static uint32_t load[2 * IDLE_LONGEST], fetched[IDLE_LONGEST]; uint32_t ncode = 0, *store = idle_known.store, nload = 0, nstore = 0, head = s->pc, low = head, high = head, pass = 1, nread; bool done = false, keep = true;
    uint64_t was[32], hi = s->hi, lo = s->lo, used = 0; memcpy(was, s->r, sizeof was);
    idle_known.pc = 0; idle_known.stored[0] = 0; idle_known.hi[0] = hi; idle_known.lo[0] = lo; memcpy(idle_known.r[0], was, sizeof was);
    nidle_read = 0; idle_device = s->io_read; s->io_read = idle_record;
    int32_t took = 0;
    for (int32_t n = 1; n <= IDLE_LONGEST && s->budget > 0 && !s->stop; n++) {
        uint32_t i = mips_fetch(s, s->pc), op = i >> 26, f = i & 63; uint64_t wr;
        if ((op >= 0x10 && op < 0x14) || op == 0x2f || op == 0x30 || op == 0x31 || op == 0x34 || op == 0x35 || op >= 0x38) { if (op != 0x3f) break; }
        if ((!op && (f == 0x0c || f == 0x0d || (f >= 0x30 && f < 0x38))) || (op == 1 && RT(i) & 0x1c)) break;
        if (s->pc >> 29 != 4 || (op != 2 && op != 3 && op != 9 && RS(i) == 0 && op >= 0x20)) break;
        if (s->pc < low) low = s->pc;
        if (s->pc > high) high = s->pc;
        if (!ncode || fetched[ncode - 1] != s->pc >> 3) fetched[ncode++] = s->pc >> 3;
        if (op != 2 && op != 3 && !(op == 9 && RS(i) == RT(i))) { used |= uses(i, &wr); used |= wr; if (op == 0x1a || op == 0x1b || op == 0x22 || op == 0x26) used |= BIT(RT(i)); }
        if (op == 3) used |= BIT(31);
        if (op >= 0x20 || op == 0x1a || op == 0x1b) {
            uint32_t a = (uint32_t)s->r[RS(i)] + (uint32_t)(int16_t)i; bool st = (op >= 0x28 && op < 0x2f) || op == 0x3f;
            if (a - KSEG0 < MIPS_RAM_SIZE) {
                if (!st) load[nload++] = a >> 3;
                else { uint32_t k = 0; while (k < nstore && store[k] != a >> 3) k++; if (k == nstore) { if (k == IDLE_STORES) break; store[nstore++] = a >> 3; idle_known.mask[k] = 0; }
                    uint32_t from = a & 7, to = from;       // the bytes of the eight. Words are in the host's order
                    switch (op) {
                    case 0x28: break;
                    case 0x29: from &= 6; to = from + 1; break;
                    case 0x2a: to = from | 3; break;
                    case 0x2b: from &= 4; to = from + 3; break;
                    case 0x2c: to = 7; break;
                    case 0x2d: from = 0; break;
                    case 0x2e: from &= 4; break;
                    default: from = 0; to = 7;
                    }
                    for (; from <= to; from++) idle_known.mask[k] |= 0xffull << ((from & 4) * 8 + 24 - 8 * (from & 3)); }
            } else if (st) break;
        }
        nread = nidle_read; bool other = (op >= 0x20 || op == 0x1a || op == 0x1b) && (uint32_t)s->r[RS(i)] + (uint32_t)(int16_t)i - KSEG0 >= MIPS_RAM_SIZE;
        int cost = mips_step_cost(s); s->budget -= cost; took += cost; dyn_stats.interpreted++;
        if (other && nread == nidle_read) keep = false;     // tile memory or ROM, which is not looked at again
        if (s->pc != head || s->in_slot) continue;
        uint64_t moved = 0; for (int v = 1; v < 32; v++) if (s->r[v] != was[v]) moved |= BIT(v);
        if (moved & used || s->hi != hi || s->lo != lo) {
            if (pass == IDLE_PASSES) keep = false;
            if (keep) {
                idle_known.hi[pass] = s->hi; idle_known.lo[pass] = s->lo; idle_known.stored[pass] = nstore; memcpy(idle_known.r[pass], s->r, sizeof was);
                for (uint32_t k = 0; k < nstore; k++) idle_known.value[pass][k] = *idle_at(store[k]);
                pass++;
            }
            continue;
        }
        uint32_t times = s->budget > 0 ? (uint32_t)(s->budget / took) : 0, bloom[32] = { 0 }; bool clash = nidle_read > IDLE_READS;
        for (uint32_t k = 0; k < nstore; k++) { bloom[store[k] >> 5 & 31] |= 1u << (store[k] & 31); clash |= store[k] >= low >> 3 && store[k] <= high >> 3; }
        for (uint32_t k = 0; k < nload && !clash; k++) if (bloom[load[k] >> 5 & 31] >> (load[k] & 31) & 1) for (uint32_t j = 0; j < nstore; j++) clash |= store[j] == load[k];
        if (clash) break;
        idle_known.used = used & ~moved & ~1ull & (BIT(32) - 1); idle_known.moved = moved; idle_known.took = took; idle_known.passes = pass; idle_known.nstore = nstore; idle_known.nread = nidle_read; idle_known.tlb = s->tlb_changes;
        for (int v = 1; v < 32; v++) idle_known.add[v] = (uint32_t)s->r[v] - (uint32_t)was[v];
        for (uint32_t k = 0; k < nstore; k++) idle_known.value[0][k] = *idle_at(store[k]);
        memcpy(load + nload, fetched, ncode * 4); nload += ncode;
        static uint16_t idle_slot[1024], idle_next[IDLE_LOADS + 1]; memset(idle_slot, 0, sizeof idle_slot); idle_known.nload = 0;      // each once
        for (uint32_t k = 0; k < nload && keep; k++) {
            uint32_t h = load[k] * 0x9e3779b1u >> 22; bool is = false;
            for (uint32_t q = idle_slot[h]; q && !is; q = idle_next[q]) is = idle_known.load[q - 1] == load[k];
            if (is) continue;
            if (idle_known.nload == IDLE_LOADS) { keep = false; break; }
            idle_known.load[idle_known.nload] = load[k]; idle_known.was[idle_known.nload++] = *idle_at(load[k]); idle_next[idle_known.nload] = idle_slot[h]; idle_slot[h] = (uint16_t)idle_known.nload;
        }
        if (keep) idle_known.pc = head;
        if (!times || (nidle_read && !(s->skip_reads && s->skip_reads(s, idle_read, nidle_read, times)))) break;
        for (int v = 1; v < 32; v++) if (moved >> v & 1) s->r[v] = (uint64_t)(int32_t)((uint32_t)s->r[v] + times * ((uint32_t)s->r[v] - (uint32_t)was[v]));
        s->budget -= (int32_t)times * took; dyn_stats.waited += times * (uint32_t)took; dyn_stats.idles++; done = true; break;
    }
    s->io_read = idle_device; return done;
}
// for checks: one round by the interpreter, from a pass that idle_again found. It has to take as long and change nothing but the counters, which are put back
static bool idle_wrong(mips_t *s) {
    uint64_t old[IDLE_STORES]; for (uint32_t k = 0; k < idle_known.nstore; k++) old[k] = *idle_at(idle_known.store[k]);
    uint64_t r[32]; memcpy(r, s->r, sizeof r); int32_t took = 0, budget = s->budget; uint32_t n = 0, pc = s->pc;
    uint32_t (*device)(mips_t *, uint32_t, uint32_t) = s->io_read;
    while (took < idle_known.took && n++ < IDLE_LONGEST) took += mips_step_cost(s);
    bool bad = s->pc != pc || s->in_slot || took != idle_known.took || s->io_read != device;
    for (int v = 1; v < 32; v++) bad |= idle_known.moved >> v & 1 ? (uint32_t)s->r[v] != (uint32_t)r[v] + idle_known.add[v] : idle_known.used >> v & 1 && s->r[v] != r[v];
    for (int v = 1; v < 32; v++) if (idle_known.moved >> v & 1) s->r[v] = r[v];
    if (s->budget > 0) s->budget = budget;
    uint32_t j = 0; for (; j < idle_known.passes; j++) { bool same = true; for (int v = 1; v < 32; v++) same &= !(idle_known.used >> v & 1) || s->r[v] == idle_known.r[j][v]; if (same) break; }
    for (uint32_t k = 0; k < idle_known.nstore && j < idle_known.passes; k++) bad |= *idle_at(idle_known.store[k]) != (old[k] ^ ((old[k] ^ idle_known.value[k < idle_known.stored[j] ? j : 0][k]) & idle_known.mask[k]));
    return bad;
}
static bool loops(uint32_t pc, const uint32_t *in, const uint32_t *at, const int *kind, int n) {
    for (int k = 0; k < n; k++) if ((kind[k] == K_COND || kind[k] == K_LIKELY) && at[k] + 4 + ((uint32_t)(int16_t)in[k] << 2) == pc && !(in[k] >> 26 == 1 && RT(in[k]) & 16)) return true;
    return false;
}
// loads what the loop uses, most used first if it is too much, and marks what it writes as not stored
static void loop_start(const uint32_t *in, int n) {
    int count[NREG] = { 0 }, total = 0; uint64_t written = 0;
    for (int k = 0; k < n; k++) { uint64_t wr, rd = uses(in[k], &wr); written |= wr; for (int v = 1; v < NREG; v++) { count[v] += (int)(rd >> v & 1) * 2 + (int)(wr >> v & 1); } }
    for (int v = 1; v < NREG; v++) total += count[v] > 0;
    for (int room = total > 8 ? 7 : total; room; room--) {
        int v = 0; for (int j = 1; j < NREG; j++) if (count[j] > count[v]) v = j;
        if (!v) break;
        count[v] = 0; pinned = 0; src(v); if (written >> v & 1) g.dirty |= BIT(v);
    }
    pinned = 0; loop_g = g; loop_at = cp; flag_of = 0; r0_on = false;
}
// if c, back to the start after `done` instructions, with every value where the start has it. False: not possible, nothing was done
static bool loop_back(int c, int done) {
    if (!loop_at || loop_site || (g.sign | 1) != BIT(NREG) - 1) return false;
    uint32_t *skip = cp; if (c != C_AL) branch(c ^ 1, cp);
    for (int v = 1; v < NREG; v++) if (g.dirty >> v & 1 && !(loop_g.host[v] >= 0 && loop_g.dirty >> v & 1)) str(peek(&g, v, R12), 8 * v);
    int from[16]; for (int h = 0; h < 16; h++) from[h] = -1;                    // host register to host register, all at once
    for (int v = 1; v < NREG; v++) if (loop_g.host[v] >= 0 && g.host[v] >= 0 && g.host[v] != loop_g.host[v]) from[loop_g.host[v]] = g.host[v];
    for (;;) {
        int any = -1, free = -1;
        for (int h = 0; h < 16; h++) if (from[h] >= 0) { any = h; bool read = false; for (int j = 0; j < 16; j++) read |= from[j] == h; if (!read) free = h; }
        if (any < 0) break;
        if (free >= 0) { movr(free, from[free]); from[free] = -1; continue; }
        movr(R12, any); for (int j = 0; j < 16; j++) if (from[j] == any) from[j] = R12;                 // a ring
    }
    for (int v = 1; v < NREG; v++) if (loop_g.host[v] >= 0 && g.host[v] < 0) { if (isk(v)) movi(loop_g.host[v], g.k[v]); else ldr(loop_g.host[v], 8 * v); }
    dpi(C_AL, SUB, 1, BUD, BUD, done); loop_site = cp; branch(C_GE, loop_at);
    dyn_stats.loops++; flush_low(&loop_g); loop_out = cp; branch(C_AL, cp);
    if (c != C_AL) patch(skip, cp);
    flag_of = 0; return true;
}

// MTC0 to Status or ERET at a. To dyn_run if an interrupt is due now or FR has changed, else on
static void emit_status(uint32_t i, uint32_t a, int done) {
    bool eret = i >> 25 & 1; int x = 0, st = OFF(cp0) + 4 * CP0_STATUS;
    if (eret) {
        ldr(0, st); dpi(C_AL, TST, 1, 0, 0, SR_ERL); add_stub(S_STEP, a, done); branch(C_NE, cp);
        dpi(C_AL, BIC, 0, 0, 0, SR_EXL); dpi(C_AL, MOV, 0, R12, 0, 0); str(R12, OFF(llbit)); ldr(R12, OFF(cp0) + 4 * CP0_EPC); str(R12, OFF(cond));
    } else x = src(RT(i));
    str(x, st);
    ldr(LR, OFF(cp0) + 4 * CP0_CAUSE); op3(AND, 0, LR, LR, x); dpi(C_AL, AND, 0, LR, LR, enc(0xff00));
    dpi(C_AL, AND, 0, R12, x, SR_IE | SR_EXL | SR_ERL); dpi(C_AL, CMP, 1, 0, R12, SR_IE); dpi(C_NE, MOV, 0, LR, 0, 0);
    dpi(C_AL, AND, 0, R12, x, enc(SR_FR)); if (!fpu_off) dpi(C_AL, EOR, 0, R12, R12, enc(SR_FR));
    op3(ORR, 1, LR, LR, R12); add_stub(S_LEAVE, eret ? 0 : a + 4, done); branch(C_NE, cp);
    regs_t q = g;
    if (!eret) { flush_exit(&q, a + 4, done); jump_to(a + 4, done); return; }
    if (!wide) flush_exit(&q, 0, done);
    give_back(done); leave_reg(-1, &q);
}

// A short function that calls none and has no loop: a block that calls it takes it in
static bool leaf(const mips_t *s, uint32_t to) {
    for (uint32_t k = 0; k < 14; k++) {
        uint32_t i = mips_fetch(s, to + 4 * k); int c = classify(i);
        if (i == 0x03e00008) return true;
        if (c != K_NORMAL || writes(i) >> 31 & 1) return false;
    }
    return false;
}
// Does the block being made go on at `to`, after the jump at a? n: its instructions so far
static bool follow(const mips_t *s, uint32_t to, uint32_t a, bool back, bool wd, const uint32_t *at, int n) {
    uint32_t p = to & 0x1fffffff;
    if (to >> 30 != 2 || to & 3 || (p & 0xfff) > 0xff0 || (p < MIPS_RAM_SIZE && page_hits[p >> 12] > 8) || idles(to)) return false;
    for (int k = 0; k < n; k++) if (at[k] == to) return false;
    if (back || leaf(s, to)) return true;
    if (to <= a && to > a - 0x1000) return false;       // most likely a loop
    uint32_t *f = &followed[to >> 2 & (HASH - 1)];      // once: more copies would cost more in the instruction cache than they save
    if (*f == to || find(to, wd)) return false;
    *f = to; return true;
}

static block_t *translate(mips_t *s, uint32_t pc, bool wd) {
    uint32_t phys = pc & 0x1fffffff;
    if (pc >> 30 != 2) return 0;                        // mapped code
    bool mixed = phys < MIPS_RAM_SIZE && page_hits[phys >> 12] > 8;     // a page of code and data is not protected: its blocks compare their code first
    int most = mixed ? 16 : MAX_LEN;
    if (nblocks == MAX_BLOCKS || cp > cold_start - 32768 || cold > code + CODE_SIZE / 4 - 32768) flush_all();
    uint32_t *cold0 = cold;

    uint32_t in[MAX_LEN + 1], at[MAX_LEN + 1], go[MAX_LEN + 1], next = pc, ra = 0; int n = 0, kind[MAX_LEN + 1], np = 0; part_t part[PARTS] = { { pc, 0 } };     // go: where the block goes on after a jump, or 0. ra: r31, if known
#define FETCH() (at[n] = next, go[n] = 0, in[n] = mips_fetch(s, next), kind[n] = classify(in[n]), next += 4, n++)
    do {
        int k = n; FETCH();
        if (kind[k] == K_NORMAL) { if (writes(in[k]) >> 31 & 1) ra = 0; continue; }
        if (kind[k] == K_STATUS) break;
        if (kind[k] == K_SLOW && !pairs(in[k], mips_fetch(s, next))) {
            if ((next & 0xfff) > 0xff8 || !split(in[k], mips_fetch(s, next), mips_fetch(s, next + 4))) break;
            FETCH(); FETCH(); kind[k] = kind[k + 2] = K_NORMAL; break;
        }
        FETCH();
        if (kind[k] == K_SLOW) { kind[k] = kind[k + 1] = K_NORMAL; if (RT(in[k]) == 31) ra = 0; continue; }      // a pair
        if (kind[k + 1] != K_NORMAL) { kind[k] = K_SLOW; break; }                   // branch and slot, both for the interpreter
        int op = in[k] >> 26; bool slot31 = writes(in[k + 1]) >> 31 & 1;
        if (kind[k] == K_COND) { if (slot31 || (op == 1 && RT(in[k]) & 16)) ra = 0; continue; }
        if (kind[k] != K_JUMP || mixed || np == PARTS - 1 || n > most - 8) break;
        bool back = in[k] == 0x03e00008; uint32_t to = back ? ra : op == 4 ? at[k] + 4 + ((uint32_t)(int16_t)in[k] << 2) : op ? ((at[k] + 4) & 0xf0000000) | (in[k] & 0x3ffffff) << 2 : 0;
        if (!to || slot31 || !follow(s, to, at[k], back, wd, at, n)) break;
        if (op == 3) ra = at[k] + 8;
        go[k] = to; part[np].n = (next - part[np].pc) >> 2; part[++np] = (part_t){ to, 0 }; next = to;
    } while (n < most - 1 && (next & 0xfff) > 4);              // a last branch's slot may be on the next page

    part[np].n = (next - part[np].pc) >> 2; memcpy(parts[nblocks], part, sizeof part);
    block_t *b = &blocks[nblocks]; uint32_t *start = cp;
    uint8_t waits = (uint8_t)wait_loop(pc, in, kind, n);
    int upto[MAX_LEN + 2]; upto[0] = 0; for (int k = 0; k <= n; k++) upto[k + 1] = upto[k] + (mips_clocks && k < n ? mips_cost(in[k]) : 1);   // what those before k take
    wide = wd; blen = upto[n]; regs_clear(); nstubs = 0; in_slot = false;
    uint32_t *look = 0;
    if (idles(pc)) { ldr(R12, OFF(idle)); dpi(C_AL, SUB, 1, R12, R12, 1); str(R12, OFF(idle)); look = cp; branch(C_LT, cp); }
    dpi(C_AL, SUB, 1, BUD, BUD, blen);
    uint32_t *out = cp; branch(C_LT, cp);
    uint32_t *stale = 0;
    if (mixed) {
        movi(0, KSEG0 | phys);
        for (int k = 0; k < n; k++) { mem(LDR, R12, 0, 4 * k); movi(LR, in[k]); dpr(k ? C_EQ : C_AL, CMP, 1, 0, R12, LR, LSL, 0); }
        stale = cp; branch(C_NE, cp);
    }
    loop_at = loop_site = loop_out = 0; flag_of = 0; r0_on = false;
    if (!wide && !mixed && !waits && loops(pc, in, at, kind, n)) loop_start(in, n);
    bool ended = false;
    for (int k = 0; k < n && !ended; k++) {
        uint32_t a = at[k], i = in[k]; pinned = 0; cur_pc = a; cur_done = (uint32_t)upto[k + 1]; cur_more = cur_done - (uint32_t)upto[k] - 1;
        if (k + 1 < n && kind[k] == K_NORMAL && pairs(i, in[k + 1])) { memory(i >> 26, RS(i), RT(i), (uint32_t)(int16_t)i, 2); k++; continue; }
        if (k + 2 < n && kind[k] == K_NORMAL && kind[k + 1] == K_JUMP && split(i, in[k + 1], in[k + 2])) { memory(i >> 26, RS(i), RT(i), (uint32_t)(int16_t)i, 3); in[k + 2] = 0; continue; }
        if (kind[k] == K_NORMAL) { normal(i); continue; }
        if (kind[k] == K_SLOW) { leave_step(&g, a, upto[k], k + 1 < n ? 2 : 1); ended = true; break; }
        if (kind[k] == K_STATUS) { emit_status(i, a, upto[k + 1]); ended = true; break; }

        uint32_t slot = in[k + 1], to = a + 4 + ((uint32_t)(int16_t)i << 2); int op = i >> 26;
        bool clash = writes(slot) & ~1ull & reads(i);
        cur_pc = a + 4; cur_done = (uint32_t)upto[k + 2]; cur_more = cur_done - (uint32_t)upto[k + 1] - 1;
#define SLOT() do { pinned = 0; in_slot = true; normal(slot); in_slot = false; pinned = 0; } while (0)
        if (op == 1 && (RT(i) & 16)) { if (RS(i) == 31) { leave_step(&g, a, upto[k], 2); ended = true; break; } putk(31, a + 8); }
        if (kind[k] == K_COND) {
            int c;
            if (clash) {
                c = cond(i); dpi(C_AL, MOV, 0, 0, 0, 0); dpi(c, MOV, 0, 0, 0, 1); str(0, OFF(cond));
                SLOT(); ldr(0, OFF(cond)); dpi(C_AL, CMP, 1, 0, 0, 0); c = C_NE;
            } else { SLOT(); c = cond(i); }
            if (to == pc && !waits && !(op == 1 && RT(i) & 16) && loop_back(c, upto[k + 2])) { k++; continue; }
            // waiting only by the wait's own branch: a later one to the same place comes when the wait is over
            add_stub(S_EXIT, to, upto[k + 2])->steps = waits == k + 2; branch(c, cp); k++; continue;
        }
        if (go[k]) { if (op == 3) putk(31, a + 8); SLOT(); k++; continue; }
        ended = true;
        if (kind[k] == K_LIKELY) {
            int c = cond(i); add_stub(S_EXIT, a + 8, upto[k + 1] + mips_clocks); branch(c ^ 1, cp);
            SLOT(); if (to == pc && loop_back(C_AL, upto[k + 2])) break;
            regs_t q = g; flush_exit(&q, to, upto[k + 2]); jump_to(to, upto[k + 2]); break;
        }
        if (op == 0) {
            bool link = (i & 63) == 9; int h = -1;
            clash |= wide || !sgn(RS(i));               // S_WIDE finds the address in s->cond
            if (clash) str(src(RS(i)), OFF(cond));
            if (link) putk(RD(i), a + 8);
            SLOT();
            // a slot that leaves a 64-bit value: the address has to be in s->cond too
            if (!clash && (g.sign | 1) != BIT(NREG) - 1) { str(src(RS(i)), OFF(cond)); clash = true; }
            if (!clash) { h = src(RS(i)); }
            regs_t q = g;
            if (wide) { give_back(upto[k + 2]); leave_reg(-1, &q); break; }
            flush_exit(&q, 0, upto[k + 2]); give_back(upto[k + 2]); leave_reg(h, &q); break;
        }
        if (op == 3) putk(31, a + 8);
        if (op < 4) to = ((a + 4) & 0xf0000000) | (i & 0x3ffffff) << 2;
        SLOT(); regs_t q = g; flush_exit(&q, to, upto[k + 2]); jump_to(to, upto[k + 2]);
    }
    if (!ended) { regs_t q = g; flush_exit(&q, next, blen); jump_to(next, blen); }
    // what hardly ever runs goes to the other half of the buffer, so that the blocks of a frame are closer together in the caches
    r0_on = false; bool rest[sizeof stubs / sizeof *stubs] = { false };
    for (int k = 0; k < nstubs; k++) { stub_t *t = &stubs[k]; rest[k] = t->kind == S_STEP || t->kind == S_LEAVE || t->kind == S_WIDE || (t->kind == S_MEM && (t->grant || t->tried)) || (t->kind == S_EXIT && t->steps); if (!rest[k]) emit_stub(t); }
    uint32_t *end = cp; int hot = nstubs; cp = cold;
    for (int k = 0; k < nstubs; k++) if (k >= hot || rest[k]) emit_stub(&stubs[k]);
    if (stale) { patch(stale, cp); movi(R12, 1); str(R12, OFF(stale)); }
    if (look) { patch(look, cp); movi(R12, 1); str(R12, OFF(idling)); dpi(C_AL, SUB, 0, BUD, BUD, blen); }
    patch(out, cp); if (loop_out) patch(loop_out, cp);
    dpi(C_AL, ADD, 0, BUD, BUD, blen);
    b->out = cp; b->end = end;
    movi(R12, wide ? 0 : ~0u); str(R12, OFF(sign)); str(R12, OFF(sign) + 4);
    movi(0, pc); branch(C_AL, leave);
    cold = cp; cp = end;

    b->pc = pc; b->entry = start; b->len = (uint16_t)blen; b->wait = waits; b->dead = false; b->back = loop_site; b->wide = wide; b->off = fpu_off;
    for (uint32_t k = hash[pc >> 2 & (HASH - 1)]; k; k = blocks[k].next) {          // jumps into a dead translation go on to this one
        block_t *o = &blocks[k];
        if (o->pc == pc && o->wide == wide && o->off == fpu_off && o->dead) { *o->entry = 0xea000000u; patch(o->entry, start); cache_clear(o->entry, o->entry + 1); }
    }
    b->next = hash[pc >> 2 & (HASH - 1)]; hash[pc >> 2 & (HASH - 1)] = nblocks++;
    for (uint32_t *k = &link_hash[pc >> 2 & (HASH - 1)]; *k;) {
        link_t *l = &links[*k];
        if (l->target != pc || l->wide != wide || l->off != fpu_off) { k = &l->next; continue; }
        *l->site = 0xea000000u; patch(l->site, start); cache_clear(l->site, l->site + 1);
        *k = l->next;
    }
    cache_clear(start, cp); cache_clear(cold0, cold);
    if (dyn_dump) { fprintf(stderr, "block %08X %s, %d instructions, %u words\n", pc, wide ? "wide" : "narrow", n, (unsigned)(cp - start + cold - cold0)); for (uint32_t *q = start; q < cp; q++) fprintf(stderr, ".word 0x%08x\n", *q); for (uint32_t *q = cold0; q < cold; q++) fprintf(stderr, ".word 0x%08x\n", *q); }
    if (!mixed) for (int q = 0; q <= np; q++) for (uint32_t f = part[q].pc & 0x1fffffff, p = f >> 12; part[q].n && p <= (f + 4 * part[q].n - 1) >> 12 && p < MIPS_RAM_SIZE >> 12; p++) if (!page_state[p] && page_hits[p] <= 8) protect(p, true);
    dyn_stats.blocks++; dyn_stats.insns += (uint32_t)n; dyn_stats.code_bytes += (uint32_t)((cp - start) * 4); dyn_stats.cold_bytes += (uint32_t)((cold - cold0) * 4); dyn_stats.wide += wide;
    return b;
}

static void discard(uint32_t from, uint32_t to) {          // blocks with an instruction in these physical addresses
    for (uint32_t k = 1; k < nblocks; k++) {
        block_t *b = &blocks[k]; if (b->dead) continue;
        bool in = false; for (int q = 0; q < PARTS && parts[k][q].n; q++) { uint32_t p = parts[k][q].pc & 0x1fffffff; in |= p < to && p + 4 * parts[k][q].n > from; }
        if (!in) continue;
        if (b->back) { *b->back = 0xe320f000u; cache_clear(b->back, b->back + 1); }        // nop: a loop that is running leaves at the end of its round
        b->dead = true; *b->entry = 0xea000000u; patch(b->entry, b->out); cache_clear(b->entry, b->entry + 1);
        uint32_t f = slot_of(b->pc, b->wide, b->off); for (int i = 0; i < 2; i++, f ^= 1) if (fast[f].entry == b->entry) fast[f].pc = nobody(f);
    }
}
// Where it was, for a crash that cannot be repeated: a line of registers, and the code round pc if it is generated
static void crashed(int sig, const siginfo_t *si, const ucontext_t *u) {
    const mcontext_t *c = &u->uc_mcontext; const unsigned long *r = &c->arm_r0; uint32_t pc = (uint32_t)c->arm_pc, at = pc - (uint32_t)(uintptr_t)code;
    dprintf(2, "signal %d at %08lx, pc %08x (code %08x, %s), lr %08lx, sp %08lx, cpsr %08lx, thread %ld\n", sig, (unsigned long)(uintptr_t)si->si_addr, (unsigned)pc, (unsigned)(uintptr_t)code, at < CODE_SIZE ? "in it" : "not in it",
        c->arm_lr, c->arm_sp, c->arm_cpsr, (long)syscall(SYS_gettid));
    for (int i = 0; i < 13; i++) dprintf(2, "r%d %08lx%s", i, r[i], i < 12 ? " " : "\n");
    if (at < CODE_SIZE) for (int i = -12; i < 5; i++) if (at + 4u * (uint32_t)i < CODE_SIZE) dprintf(2, "%08x%s", (unsigned)code[at / 4 + (uint32_t)i], i < 4 ? " " : "\n");
}
static void fault(int sig, siginfo_t *si, void *ctx) {  // a write to a translated page
    uintptr_t off = (uintptr_t)si->si_addr - (uintptr_t)ram_host;
    uint32_t page = (uint32_t)(off >> 12);
    if (off >= MIPS_RAM_SIZE || !page_state[page]) { crashed(sig, si, ctx); signal(sig, SIG_DFL); return; }
    discard(page << 12, (page + 1) << 12);
    if (page_hits[page] < 255) page_hits[page]++;
    protect(page, false);
    dyn_stats.page_faults++;
}

uint8_t *dyn_alloc_ram(void) {
    uint8_t *p = mmap((void *)(uintptr_t)(KSEG0 - GUARD), MIPS_RAM_SIZE + 2 * GUARD, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != (void *)(uintptr_t)(KSEG0 - GUARD)) { perror("RAM at 0x80000000"); exit(1); }
    ram_host = p + GUARD; mprotect(ram_host, MIPS_RAM_SIZE, PROT_READ | PROT_WRITE);
    return ram_host;
}

static void emit_access(uint32_t **at, uintptr_t f) {   // address in r0, opcode in r12; r1-r11 are kept. Z: it failed
    *at = cp;
    w(0xe92d400e); movr(1, 0); movr(2, R12); movr(0, ST); call(f); dpi(C_AL, CMP, 1, 0, 0, 0); w(0xe8bd800e);
}

static void probe(void) {                               // lr: the slot of the address in r0. Goes on when neither it nor the one beside it has the address
    for (int i = 0; i < 2; i++) { if (i) dpi(C_AL, EOR, 0, LR, LR, 8); mem(LDR, R12, LR, 0); op3(CMP, 1, 0, R12, 0); w(0x05900000u | (uint32_t)LR << 16 | (uint32_t)PC << 12 | 4); }
}
void dyn_init(void) {
#ifdef DYN_TRACE                                        // for bench/trace_dyn.sh: at a known address, with a mark to call at its start
    code = mmap((void *)0x60000000, CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
#else
    code = mmap(0, CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    if (code == MAP_FAILED) { perror("mmap"); exit(1); }
    _Static_assert(sizeof *blocks == 32, "one cache line"); blocks = aligned_alloc(32, MAX_BLOCKS * sizeof *blocks); memset(blocks, 0, MAX_BLOCKS * sizeof *blocks); parts = calloc(MAX_BLOCKS, sizeof *parts);
    cp = code;
#ifdef DYN_TRACE
    w(0xe12fff1e);                                      // bx lr
#endif
    enter = (void (*)(mips_t *, uint32_t *))(uintptr_t)cp;
    w(0xe92d4ff8); w(0xed2d8b10);                       // push {r3-r11, lr}; vpush {d8-d15}
    movr(ST, 0); movr(R12, 1); dpi(C_AL, ADD, 0, 0, ST, enc(OFF(f)));
    w(0xecb00b20); w(0xecd00b20);                       // vldmia r0!, {d0-d15}; vldmia r0, {d16-d31}
    ldr(BUD, OFF(budget)); w(0xe12fff1cu);
    dispatch = cp;                                      // narrow, to the MIPS address in r0
    ldr(LR, OFF(jumps)); dpr(C_AL, EOR, 0, R12, 0, 0, LSR, FOLD); w(0xe7e00050u | (FAST_BITS - 1u) << 16 | (uint32_t)R12 << 12 | 2u << 7 | (uint32_t)R12); dpr(C_AL, ADD, 0, LR, LR, R12, LSL, 3);
    probe();
    dpi(C_AL, MVN, 0, R12, 0, 0); str(R12, OFF(sign)); str(R12, OFF(sign) + 4);
    leave = cp;
    str(0, OFF(pc)); str(BUD, OFF(budget)); dpi(C_AL, ADD, 0, 0, ST, enc(OFF(f)));
    w(0xec800b1a); w(VSTR | (uint32_t)ST << 16 | vd(14) | (uint32_t)(OFF(f) + 8 * 14) / 4);         // vstmia r0, {d0-d12}
    dpi(C_AL, ADD, 0, 0, 0, 128); w(0xecc00b20);        // vstmia r0, {d16-d31}
    w(0xecbd8b10); w(0xe8bd8ff8);
    // Both take the MIPS address in r0, with every lower half in r[]. Four values at a time: r1 r3 r5 r7 are the lower halves, r2 r4 r6 r8 the upper
    widened = cp;                                       // the upper halves that `sign` names are made, then as a wide block's
    movr(LR, ST); ldr(10, OFF(sign));
    for (int n = 0; n < NREG; n += 4) {
        int m = n < 32 ? 4 : 2; uint32_t list = n < 32 ? 0x1fe : 0x1e;
        if (n == 32) ldr(10, OFF(sign) + 4);
        w(0xe89e0000u | list);                          // ldmia lr, {..}
        for (int k = 0; k < m; k++) { dpi(C_AL, TST, 1, 0, 10, enc(1u << ((n + k) & 31))); dpr(C_NE, MOV, 0, 2 + 2 * k, 0, 1 + 2 * k, ASR, 31); }
        w(0xe8ae0000u | list);                          // stmia lr!, {..}
    }
    dpi(C_AL, MOV, 0, R12, 0, 0); str(R12, OFF(sign)); str(R12, OFF(sign) + 4);
    uint32_t *to_wide = cp; branch(C_AL, cp);
    dispatch_wide = cp;                                 // from a wide block, `sign` 0: to a narrow one if every upper half is a sign
    uint32_t *out[9]; int no = 0;
    dpi(C_AL, ADD, 0, LR, ST, enc(8 * HI));             // LO first: that is where one mostly is
    for (int g4 = 0; g4 < 9; g4++) {
        if (g4 == 1) movr(LR, ST);
        w(0xe8be0000u | (g4 ? 0x1fe : 0x1e));           // ldmia lr!, {..}
        for (int k = 0; k < (g4 ? 4 : 2); k++) dpr(k ? C_EQ : C_AL, CMP, 1, 0, 2 + 2 * k, 1 + 2 * k, ASR, 31);
        out[no++] = cp; branch(C_NE, cp);
    }
    branch(C_AL, dispatch);
    patch(to_wide, cp); while (no) patch(out[--no], cp);
    ldr(LR, OFF(jumps)); dpi(C_AL, ADD, 0, LR, LR, enc(FAST * sizeof *fast)); dpr(C_AL, EOR, 0, R12, 0, 0, LSR, FOLD); w(0xe7e00050u | (FAST_BITS - 1u) << 16 | (uint32_t)R12 << 12 | 2u << 7 | (uint32_t)R12); dpr(C_AL, ADD, 0, LR, LR, R12, LSL, 3);
    probe();
    branch(C_AL, leave);
    emit_access(&load, (uintptr_t)dyn_load); emit_access(&store, (uintptr_t)dyn_store);
    // a word to a device: address in r0, value in r12; as emit_access. RAM, ROM and what has no translation go through dyn_store
    store_word = cp;
    w(0xe92d400e); ldr(3, OFF(page)); movs(1, 0, LSR, 12); w(0xe7933101u);          // ldr r3, [r3, r1, lsl #2]
    movr(1, 0); w(0xe7c1101fu); movs(2, 3, LSR, 12); w(0xe7df1612u);                // bfc r1, #0, #2; bfi r1, r2, #12, #20
    dpi(C_AL, TST, 1, 0, 3, PAGE_WRITE); uint32_t *no1 = cp; branch(C_EQ, cp);
    dpi(C_AL, CMP, 1, 0, 1, enc(0x20000000)); uint32_t *no2 = cp; branch(C_CC, cp);
    dpi(C_AL, SUB, 0, LR, 1, enc(0x20000000)); dpi(C_AL, SUB, 0, LR, LR, enc(SHADOW_BASE - 0x20000000)); dpi(C_AL, CMP, 1, 0, LR, enc(SHADOW_SIZE)); uint32_t *no3 = cp; branch(C_CC, cp);
    ldr(LR, OFF(io_write)); movr(2, R12); dpi(C_AL, MVN, 0, 3, 0, 0); movr(0, ST); w(0xe12fff30u | LR);
    dpi(C_AL, MOV, 1, 0, 0, 1); w(0xe8bd800e);
    patch(no1, cp); patch(no2, cp); patch(no3, cp);
    str(R12, OFF(tmp)); dpi(C_AL, MOV, 0, R12, 0, 0x2b); w(0xe8bd400e); branch(C_AL, store);
    cache_clear(code, cp); code_start = cp; cold = cold_start = code + CODE_SIZE / 8; nblocks = nlinks = 1; fast_clear();
    struct sigaction sa = { .sa_sigaction = fault, .sa_flags = SA_SIGINFO }; sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0);
}

void dyn_reset(void) { flush_all(); dyn_direct_forget(); memset(page_hits, 0, sizeof page_hits); memset(hinted, 0, sizeof hinted); idle_known.pc = 0; idle_known.took = 0; }

void dyn_mark_devices(uint32_t phys, uint32_t bytes, bool on) { memset(hinted + (phys >> 5), on ? 0xff : 0, (bytes + 31) >> 5); }

// r[], hi and lo, two or four at a time. NEON is free here: enter() has put the FPU registers away
static inline uint32x4_t bits(uint32_t m, int n) { return vtstq_u32(vdupq_n_u32(m >> n), (uint32x4_t){ 1, 2, 4, 8 }); }
static void widen(mips_t *s) {                          // the upper halves that the code left as signs
    if (!(s->sign[0] | s->sign[1])) return;
    for (int n = 0; n < 32; n += 4) {
        int32x4x2_t v = vld2q_s32((int32_t *)&s->r[n]);
        v.val[1] = vbslq_s32(bits(s->sign[0], n), vshrq_n_s32(v.val[0], 31), v.val[1]); vst2q_s32((int32_t *)&s->r[n], v);
    }
    if (s->sign[1] >> (HI - 32) & 1) s->hi = (uint64_t)(int32_t)s->hi;
    if (s->sign[1] >> (LO - 32) & 1) s->lo = (uint64_t)(int32_t)s->lo;
    s->sign[0] = s->sign[1] = 0;
}
static bool is_wide(const mips_t *s) {                  // of a state with all its upper halves
    int32x4_t d = vdupq_n_s32(0);
    for (int n = 0; n < 32; n += 4) { int32x4x2_t v = vld2q_s32((const int32_t *)&s->r[n]); d = vorrq_s32(d, veorq_s32(v.val[1], vshrq_n_s32(v.val[0], 31))); }
    int32x2x2_t h = vld2_s32((const int32_t *)&s->hi);
    int32x2_t e = vorr_s32(vorr_s32(vget_low_s32(d), vget_high_s32(d)), veor_s32(h.val[1], vshr_n_s32(h.val[0], 31)));
    return vget_lane_u64(vreinterpret_u64_s32(e), 0);
}

void dyn_run(mips_t *s, int32_t n) {
    dyn_direct(s); s->budget = s->length = n; s->credit = 0; s->sign[0] = s->sign[1] = 0; s->steps = s->hint = s->waiting = s->stale = s->idling = 0; s->idle = idle_known.pc ? 0 : 2; idle_known.tries = 0;
    bool known = false, wd = false;                     // known: wd is right, and if it is false the upper halves may be stale
    while ((s->budget > 0 || (dyn_late && s->steps)) && !s->stop) {        // steps: a branch may have been half done
        if (s->credit) { s->budget -= s->credit; s->credit = 0; if (s->budget <= 0 && !s->steps) break; }
        if (s->hint) { uint32_t p = s->hint & 0x1fffffff; s->hint = 0; uint32_t k = hint_at(p); if (k != ~0u) { hinted[k >> 5] |= (uint8_t)(1 << (k >> 2 & 7)); discard(p, p + 4); dyn_stats.hints++; } }
        if (s->stale) { s->stale = 0; discard(s->pc & 0x1fffffff, (s->pc & 0x1fffffff) + 4); }
        if (!s->steps && mips_irq_pending(s)) mips_take_irq(s);
        fpu_off = !(s->cp0[CP0_STATUS] & SR_FR); s->jumps = fast + (fpu_off ? 2 * FAST : 0);       // fatfurwa changes it in its interrupt handler
        if (s->idling) { s->idling = 0; widen(s); known = false;
            int k = idle_known.pc ? idle_again(s) : -1;
            s->idle = k > 0 || s->budget < idle_known.took ? 1 << 30 : !k && idle_known.tries++ < IDLE_TRIES ? 1 : idle_rounds(s) ? 1 << 30 : 1000; continue; }       // less than a round: not worth a look
        block_t *b = 0;
        if (!s->steps && !s->in_slot) {
            if (!known) { widen(s); wd = is_wide(s); known = true; }
            uint32_t k = slot_of(s->pc, wd, fpu_off);
            b = fast_find(s->pc, k); if (!b) { b = find(s->pc, wd); if (!b) b = translate(s, s->pc, wd); }
        }
        if (s->waiting) { s->waiting = 0; if (b && b->wait && !b->dead) { wait(s, b); if (s->budget <= 0) break; } }
        if (b && s->budget < b->len && dyn_late) { s->credit = b->len - s->budget; s->budget = b->len; }
        if (!b || s->budget < b->len) {
#ifdef DYN_COUNT
            { extern uint32_t dyn_count[3][65536]; uint32_t i = mips_fetch(s, s->pc), o = i >> 26; int w = b ? 2 : s->steps ? 0 : 1; dyn_count[w][o << 10 | (o == 0 ? i & 63 : o >= 16 && o < 20 ? 512 | (i >> 21 & 15) << 5 | ((i >> 25 & 1) ? i & 31 : 0) : 0)]++; }
#endif
            widen(s); s->budget -= mips_step_cost(s); known = false; if (s->steps) s->steps--;
            dyn_stats.interpreted++;
            if (b) while (s->budget > 0 && !s->stop) { if (mips_irq_pending(s)) mips_take_irq(s); s->budget -= mips_step_cost(s); dyn_stats.interpreted++; }     // too little is left for the block
            dyn_direct(s); continue;
        }
        { uint32_t k = slot_of(s->pc, wd, fpu_off); fast_put(s->pc, k, b, b->entry); }
        dyn_stats.entries++;
        enter(s, b->entry);
        // all signs: still narrow. Else look
        known = !wd && s->sign[0] == ~0u && (s->sign[1] & 3) == 3;
    }
    s->budget -= s->credit; s->credit = 0;
    widen(s);
}

#ifdef DYN_TRACE
void dyn_mark(void) { ((void (*)(void))(uintptr_t)code)(); }
void dyn_print(void) {
    fprintf(stderr, "stubs %08x\n# %u entries from C, %u interpreted, %u hints, %u faults, %u blocks since the mark\n", (uint32_t)(uintptr_t)code_start, dyn_stats.entries, dyn_stats.interpreted, dyn_stats.hints, dyn_stats.page_faults, dyn_stats.blocks);
    const struct { const char *n; uint32_t *at; } name[] = { { "enter", (uint32_t *)(uintptr_t)enter }, { "dispatch", dispatch }, { "leave", leave }, { "widened", widened }, { "dispatch_wide", dispatch_wide }, { "load", load }, { "store", store },
        { "store_word", store_word } };
    for (unsigned k = 0; k < sizeof name / sizeof *name; k++) fprintf(stderr, "name %08x %s\n", (uint32_t)(uintptr_t)name[k].at, name[k].n);
    for (uint32_t i = 1; i < nblocks; i++) if (!blocks[i].dead) fprintf(stderr, "block %08x %08x %08x %d %d\n", (uint32_t)(uintptr_t)blocks[i].entry, (uint32_t)(uintptr_t)blocks[i].end, blocks[i].pc, blocks[i].wide, blocks[i].len);
    for (uint32_t *p = code; p < cold; p++) { if (p == cp) p = cold_start; fprintf(stderr, "code %08x %08x\n", (uint32_t)(uintptr_t)p, *p); }
}
#endif

uint32_t dyn_where(uintptr_t host, uint32_t **from, uint32_t **to) {
    for (uint32_t i = 1; i < nblocks; i++) if (host >= (uintptr_t)blocks[i].entry && host < (uintptr_t)blocks[i].end) { *from = blocks[i].entry; *to = blocks[i].end; return blocks[i].pc; }
    return 0;
}
