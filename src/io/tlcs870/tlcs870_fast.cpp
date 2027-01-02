// SPDX-License-Identifier: GPL-3.0-or-later
// run_until's loop with every instruction in ROM decoded once, for those that the I/O board's program uses most. The rest, and every address that is not ROM, goes to
// decode(), MAME's code. What each does, flags included, is what MAME's functions do (tlcs870_ops*.cpp); bench/check_mcu_fast.cpp compares the two.
#include "tlcs870.h"
#include <algorithm>

namespace {
// Those with a memory operand are there three times: any address, memory at a fixed one (_X), (HL). ALUI is there for each operation
#define PLAIN(K) \
	K(SLOW) K(GOTO) K(NOP) K(RET) K(CALL) K(JP) K(JPR) K(JPM) K(JCC) K(PUSH) K(POP) K(INC16) K(DEC16) K(LDI16) K(LDR16) K(ALUI16) K(ALUR16) K(INC) \
	K(DEC) K(LDI) K(LDR) K(SHLC) K(SHRC) K(ROLC) K(RORC) K(ALURG) K(XCH) K(CLRCF) K(SETCF) K(CPLCF) K(BANK) K(PUSHF) K(POPF) K(RETI) K(RSETB) K(RCLRB) \
	K(RCPLB) K(RSTCB) K(RXORB) K(RTSTB) K(TSTP) \
	K(ALUI) K(ALUI_1) K(ALUI_2) K(ALUI_3) K(ALUI_4) K(ALUI_5) K(ALUI_6) K(ALUI_7)
#define MEMORY(K) \
	K(LDM16) K(STM16) K(STI16) K(INCM) K(DECM) K(LDM) K(STM) K(STMZ) K(STI) K(MOVM) K(MOVMZ) K(MOVMH) K(ALUM) K(ALUMI) K(ALUMH) K(SETB) K(CLRB) K(CPLB) \
	K(STCB) K(XORB) K(TSTB)
#define ONE(k) k,
#define THREE(k) k, k##_X, k##_HL,
enum kind : uint8_t { PLAIN(ONE) MEMORY(THREE) KINDS };
#undef ONE
#undef THREE
enum { J = 0x80, Z = 0x40, C = 0x20, H = 0x10, MODE_X = 0, MODE_HL = 3 };
// bit n: taken when the flags JZCH are n
constexpr uint16_t when(int c)
{
	uint16_t m = 0;
	for (int f = 0; f < 16; f++) { const bool j = f & 8, z = f & 4, y = f & 2; const bool t[8] = { z, !z, y, !y, y || z, !(y || z), j, !j }; if (t[c]) m |= 1 << f; }
	return m;
}
constexpr uint16_t taken[8] = { when(0), when(1), when(2), when(3), when(4), when(5), when(6), when(7) };
inline uint32_t half(const uint8_t *r, int n) { uint16_t v; memcpy(&v, r + 2 * n, 2); return v; }
inline void half(uint8_t *r, int n, uint32_t v) { const uint16_t x = uint16_t(v); memcpy(r + 2 * n, &x, 2); }
// MAME's additions and subtractions leave J as it was and copy Z to C
template <int BITS> inline uint32_t alu(int op, uint32_t a, uint32_t b, uint32_t &f)
{
	constexpr uint32_t all = (1u << BITS) - 1, low = BITS == 8 ? 0xf : 0xff; uint32_t v;
	if (op == 7) { f = (f & 0xf) | (a < b ? C : 0) | ((a & low) < (b & low) ? H : 0) | (a == b ? Z | J : 0); return a; }
	switch (op)
	{
	case 0: b += f >> 5 & 1; [[fallthrough]];
	case 1: v = (a + b) & all; f = (f & (J | 0xf)) | (v ? 0 : Z | C) | ((a & low) + (b & low) > low ? H : 0); return v;
	case 2: b += f >> 5 & 1; [[fallthrough]];
	case 3: v = (a - b) & all; f = (f & (J | 0xf)) | (v ? 0 : Z | C) | ((a & low) < (b & low) ? H : 0); return v;
	case 4: v = a & b; break;
	case 5: v = a ^ b; break;
	default: v = a | b; break;
	}
	f = (f & ~uint32_t(J | Z)) | (v ? 0 : J | Z); return v;
}
}

bool tlcs870_device::decode_fast(uint16_t pc, fast_op &o)
{
	const uint8_t *p = m_rom; const auto at = [&](int n) { return p[uint16_t(pc + n)]; }; const auto word = [&](int n) { return uint16_t(at(n) | at(n + 1) << 8); };
	const uint8_t a = at(0); int len = 1; bool memory = false; o = fast_op(); o.kind = SLOW; o.pc = pc; if (pc < 0xc000 || pc > 0xfff0) return false;
	const auto is = [&](kind k, int cycles, int n) { o.kind = k; o.cycles = uint8_t(cycles); len = n; memory = k >= LDM16; };
	const int r = a & 7;
	if (a == 0x00) is(NOP, 1, 1);
	else if (a == 0x04) is(RETI, 6, 1);
	else if (a == 0x05) is(RET, 6, 1);
	else if (a == 0x06) is(POPF, 3, 1);
	else if (a == 0x07) is(PUSHF, 2, 1);
	else if (a == 0x0c) is(CLRCF, 1, 1);
	else if (a == 0x0d) is(SETCF, 1, 1);
	else if (a == 0x0e) is(CPLCF, 1, 1);
	else if (a == 0x0f) { is(BANK, 4, 2); o.r = at(1) & 15; }
	else if (a >= 0x10 && a < 0x14) { is(INC16, 2, 1); o.r = a & 3; }
	else if (a >= 0x14 && a < 0x18) { is(LDI16, 3, 3); o.r = a & 3; o.imm = word(1); }
	else if (a >= 0x18 && a < 0x1c) { is(DEC16, 2, 1); o.r = a & 3; }
	else if (a >= 0x1c && a < 0x20) is(kind(SHLC + (a & 3)), 1, 1);
	else if (a == 0x20 || a == 0x28) { is(a & 8 ? DECM : INCM, 5, 2); o.x = at(1); }
	else if (a == 0x21 || a == 0x29) { is(a & 8 ? DECM : INCM, 4, 1); o.mode = MODE_HL; }
	else if (a == 0x22) { is(LDM, 3, 2); o.x = at(1); }
	else if (a == 0x23) { is(LDM, 2, 1); o.mode = MODE_HL; }
	else if (a == 0x24) { is(STI16, 6, 4); o.x = at(1); o.imm = word(2); }
	else if (a == 0x25) { is(STI16, 5, 3); o.mode = MODE_HL; o.imm = word(1); }
	else if (a == 0x26) { is(MOVMZ, 5, 3); o.x = at(1); o.imm = at(2); }
	else if (a == 0x2a) { is(STMZ, 3, 2); o.x = at(1); }
	else if (a == 0x2b) { is(STM, 2, 1); o.mode = MODE_HL; }
	else if (a == 0x2c) { is(STI, 4, 3); o.x = at(1); o.imm = at(2); }
	else if (a == 0x2d) { is(STI, 3, 2); o.mode = MODE_HL; o.imm = at(1); }
	else if (a == 0x2e) { is(STI, 4, 2); o.x = at(1); }
	else if (a == 0x2f) { is(STI, 2, 1); o.mode = MODE_HL; }
	else if (a >= 0x30 && a < 0x38) { is(LDI, 2, 2); o.r = r; o.imm = at(1); }
	else if (a >= 0x40 && a < 0x50) { is(a & 8 ? CLRB : SETB, 5, 2); o.x = at(1); o.s = uint8_t(1 << r); }
	else if (a >= 0x50 && a < 0x58) { is(LDR, 1, 1); o.s = r; }
	else if (a >= 0x58 && a < 0x60) { is(LDR, 1, 1); o.r = r; }
	else if (a >= 0x60 && a < 0x70) { is(a & 8 ? DEC : INC, 1, 1); o.r = r; }
	else if (a >= 0x70 && a < 0x78) { is(kind(ALUI + r), 2, 2); o.imm = at(1); }
	else if (a >= 0x78 && a < 0x80) { is(ALUM, 4, 2); o.s = r; o.x = at(1); }
	else if (a >= 0x80 && a < 0xc0) { is(JCC, 2, 1); o.extra = taken[a & 0x20 ? 7 : 6]; o.imm = uint16_t(pc + 2 + ((a & 0x1f) ^ 0x10) - 0x10); }
	else if (a >= 0xd0 && a < 0xd8) { is(JCC, 2, 2); o.extra = taken[r]; o.imm = uint16_t(pc + 2 + int8_t(at(1))); }
	else if (a >= 0xd8 && a < 0xe0) { is(TSTB, 4, 2); o.x = at(1); o.s = uint8_t(1 << r); }
	else if (a == 0xfb) { is(JP, 4, 2); o.imm = uint16_t(pc + 2 + int8_t(at(1))); }
	else if (a == 0xfe) { is(JP, 4, 3); o.imm = word(1); }
	else if (a == 0xfc) { is(CALL, 6, 3); o.imm = word(1); }
	else if (a >= 0xe0 && a < 0xe8)
	{
		const int base = get_base_srcdst_cycles(r); int n = 1; if (r == 0 || r == 4) o.x = at(n++);
		const uint8_t b = at(n++); const int q = b & 7; o.mode = uint8_t(r); o.extra = uint16_t(pc + 2);
		if (b >= 0x14 && b < 0x18) { is(LDM16, base + 4, n); o.r = b & 3; }
		else if (b == 0x20 || b == 0x28) is(b & 8 ? DECM : INCM, base + 4, n);
		else if (b == 0x26) { o.imm = at(n); is(MOVM, base + 5, n + 1); }
		else if (b == 0x27) is(MOVMH, base + 4, n);
		else if (b == 0xfe) is(JPM, base + 5, n);
		else if (b >= 0x40 && b < 0x50) { is(b & 8 ? CLRB : SETB, base + 4, n); o.s = uint8_t(1 << q); }
		else if (b >= 0x58 && b < 0x60) { is(LDM, base + 3, n); o.r = uint8_t(q); }
		else if (b >= 0x60 && b < 0x68) { is(ALUMH, base + (q == 7 ? 6 : 5), n); o.s = uint8_t(q); }
		else if (b >= 0x70 && b < 0x78) { o.imm = at(n); is(ALUMI, base + (q == 7 ? 5 : 4), n + 1); o.s = uint8_t(q); }
		else if (b >= 0x78 && b < 0x80) { is(ALUM, base + 3, n); o.s = uint8_t(q); }
		else if (b >= 0xc0 && b < 0xd0) { is(b & 8 ? STCB : CPLB, base + 4, n); o.s = uint8_t(1 << q); }
		else if (b >= 0xd0 && b < 0xe0) { is(b & 8 ? TSTB : XORB, base + 3, n); o.s = uint8_t(1 << q); }
	}
	else if (a >= 0xe8 && a < 0xf0)
	{
		const uint8_t b = at(1); const int q = b & 7;
		if (b == 0x06 || b == 0x07) { is(b & 1 ? PUSH : POP, b & 1 ? 4 : 5, 2); o.r = a & 3; }
		else if (b >= 0x14 && b < 0x18) { is(LDR16, 2, 2); o.r = b & 3; o.s = a & 3; }
		else if (b >= 0x1c && b < 0x20) { is(kind(SHLC + (b & 3)), 2, 2); o.r = r; }
		else if (b >= 0x30 && b < 0x38) { is(ALUR16, 4, 2); o.r = a & 3; o.s = uint8_t(q); }
		else if (b >= 0x38 && b < 0x40) { is(ALUI16, 4, 4); o.r = a & 3; o.s = uint8_t(q); o.imm = word(2); }
		else if (b >= 0x40 && b < 0x50) { is(b & 8 ? RCLRB : RSETB, 3, 2); o.r = r; o.s = uint8_t(1 << q); }
		else if (b >= 0x58 && b < 0x60) { is(LDR, 2, 2); o.r = uint8_t(q); o.s = r; }
		else if (b >= 0x60 && b < 0x68) { is(ALURG, 2, 2); o.s = uint8_t(q); o.x = r; }
		else if (b >= 0x68 && b < 0x70) { is(ALURG, 3, 2); o.s = uint8_t(q); o.r = r; }
		else if (b >= 0x70 && b < 0x78) { is(kind(ALUI + q), 3, 3); o.r = r; o.imm = at(2); }
		else if (b == 0x9e || b == 0x9f) { is(TSTP, 4, 2); o.r = b & 1 ? REG_HL : REG_DE; o.s = r; }
		else if (b >= 0xa8 && b < 0xb0) { is(XCH, 3, 2); o.r = uint8_t(q); o.s = r; }
		else if (b >= 0xc0 && b < 0xd0) { is(b & 8 ? RSTCB : RCPLB, b & 8 ? 2 : 3, 2); o.r = r; o.s = uint8_t(1 << q); }
		else if (b >= 0xd0 && b < 0xe0) { is(b & 8 ? RTSTB : RXORB, 2, 2); o.r = r; o.s = uint8_t(1 << q); }
		else if (b == 0xfe) { is(JPR, 3, 2); o.r = a & 3; }
	}
	else if (a >= 0xf0 && a < 0xf8 && r != 1 && r != 5)
	{
		const int base = get_base_srcdst_cycles(r); int n = 1; if (r == 0 || r == 4) o.x = at(n++);
		const uint8_t b = at(n++); o.mode = uint8_t(r);
		if (b >= 0x10 && b < 0x14) { is(STM16, base + 4, n); o.r = b & 3; }
		else if (b == 0x2c) { o.imm = at(n); is(STI, base + 4, n + 1); }
		else if (b >= 0x50 && b < 0x58) { is(STM, base + 3, n); o.r = b & 7; }
	}
	o.next = uint16_t(pc + len);
	if (memory && o.mode == MODE_HL) o.kind = uint8_t(o.kind + 2);
	else if (memory && o.mode == MODE_X && o.x >= 0x40) o.kind++;
	return o.kind != SLOW && o.kind != RET && o.kind != RETI && o.kind != JP && o.kind != JPR && o.kind != JPM;
}
// The instruction at an address, and with a new one all that run on from it
uint32_t tlcs870_device::find_fast(uint16_t pc)
{
	if (pc < 0xc000) { m_fast[0].kind = SLOW; m_fast[0].pc = pc; return 0; }
	if (m_fast_at[pc - 0xc000]) return m_fast_at[pc - 0xc000];
	const uint32_t first = m_fast_n;
	for (;;)
	{
		fast_op &o = m_fast[m_fast_n];
		if (const uint16_t there = m_fast_at[pc - 0xc000]) { o = fast_op(); o.kind = GOTO; o.pc = pc; o.target = there; m_fast_n++; return first; }
		m_fast_at[pc - 0xc000] = uint16_t(m_fast_n++);
		if (!decode_fast(pc, o)) return first;
		pc = o.next;
	}
}
// All but memory. The value, with bit 8 if it is a register of the chip, which can start a timer, ask for an interrupt or change the bank
__attribute__((noinline)) uint32_t tlcs870_device::fast_sfr_r(uint32_t a, int pins, int64_t time, uint32_t f)
{
	a &= 0xffff; if (a - 0xf80 < 0x80) return m_ram[a];
	if (a >= 0x40) return 0;
	m_time = time; m_F = uint16_t(f); m_read_input_port = pins; return sfr_r(a) | 0x100;
}
__attribute__((noinline)) uint32_t tlcs870_device::fast_sfr_w(uint32_t a, uint32_t v, int64_t time, uint32_t f)
{
	if (a >= 0x40) return 0;
	m_time = time; m_F = uint16_t(f); sfr_w(a, uint8_t(v)); return 0x100;
}


// From m_time to the next timer or t. `left` counts the clocks down to `end`; while a register of the chip has been used (`look`) it is FAR less, so that the one
// comparison after an instruction finds that too. Nothing here takes the address of a local: they stay in registers
void tlcs870_device::run_fast(int64_t t)
{
#define ONE(k) &&L_##k,
#define THREE(k) &&L_##k, &&L_##k##_X, &&L_##k##_HL,
	static const void *const label[KINDS] = { PLAIN(ONE) MEMORY(THREE) };
#undef ONE
#undef THREE
#define INLINE __attribute__((always_inline))
	constexpr int32_t FAR = 1 << 30;
	int64_t end = m_time; int32_t left = -FAR; uint32_t f = m_F, a, v; bool done = m_done, look = true; uint8_t *const ram = m_ram, *r = m_intram + m_RBS * 8; fast_op *const ops = m_fast; const fast_op *o = ops + find_fast(m_pc.w.l);
	const auto now = [&]() INLINE { return end - (look ? left + FAR : left); };
	const auto until = [&]() INLINE { return std::min(t, std::min(m_tc2_at, m_sio_at)); };
	const auto limit = [&](int64_t time) INLINE { left = int32_t(std::min<int64_t>(std::max<int64_t>(until() - time, 0), FAR - 1000)); end = time + left; };
	const auto noted = [&]() INLINE { done = true; if (!look) { look = true; left -= FAR; } };
	const auto rd = [&](uint32_t at, int pins) INLINE  // GCC 10 takes no return type after an attribute: the casts
	{
		if (__builtin_expect(at - 0x40 < 0x200, 1)) return uint32_t(ram[at]);
		if (at - 0xc000 < 0x4000) return uint32_t(m_rom[at]);
		const uint32_t x = fast_sfr_r(at, pins, now(), f); if (x & 0x100) noted();
		return x & 0xff;
	};
	const auto put = [&](uint32_t at, uint32_t x) INLINE { done |= ram[at] != uint8_t(x); ram[at] = uint8_t(x); };
	const auto wr = [&](uint32_t at, uint32_t x) INLINE
	{
		at &= 0xffff; if (__builtin_expect(at - 0x40 < 0x200 || at - 0xf80 < 0x80, 1)) { put(at, x); return; }
		if (fast_sfr_w(at, x, now(), f)) { noted(); r = m_intram + m_RBS * 8; }
	};
	const auto address = [&]() INLINE
	{
		uint32_t x;
		switch (o->mode)
		{
		case MODE_X: return uint32_t(o->x);
		case MODE_HL: return uint32_t(half(r, REG_HL));
		case 1: return uint32_t(uint16_t(o->extra + r[REG_A]));
		case 2: return uint32_t(half(r, REG_DE));
		case 4: return uint32_t(uint16_t(half(r, REG_HL) + o->x));
		case 5: return uint32_t(uint16_t(half(r, REG_HL) + r[REG_C]));
		case 6: x = half(r, REG_HL); half(r, REG_HL, x + 1); return x;
		default: x = uint16_t(half(r, REG_HL) - 1); half(r, REG_HL, x); return x;
		}
	};
	const auto zero = [&](uint32_t x) INLINE { f = (f & ~uint32_t(Z)) | J | (x ? 0 : Z); };
	const auto was = [&](uint32_t set) INLINE { f = (f & ~uint32_t(Z | J)) | (set ? 0 : Z | J); };
	const auto carry = [&](uint32_t c, uint32_t x) INLINE { f = (f & (H | 0xf)) | (c ? J | C : 0) | (x ? 0 : Z); };
	const auto test = [&](uint32_t x) INLINE { f = x ? (f | C) & ~uint32_t(J) : (f & ~uint32_t(C)) | J; };
	const auto flip = [&](uint32_t x) INLINE { f = (!(f & C) != !x) ? f | C | J : f & ~uint32_t(C | J); };
	const auto down = [&](uint32_t x, uint32_t all) INLINE { f = (f & ~uint32_t(Z | J)) | (x ? 0 : Z) | (x == all ? J : 0); };
	const auto back = [&](uint32_t to) INLINE   // after a jump back, its clocks counted: as backwards()
	{
		uint64_t regs; memcpy(&regs, r, 8); const int64_t time = now();
		if (!done && m_wait == to && m_wait_regs == regs && m_wait_sp == m_sp.w.l && m_wait_f == f && left > 0) { const int32_t round = int32_t(time - m_wait_at); left -= left / round * round; }
		done = false; m_wait = uint16_t(to); m_wait_regs = regs; m_wait_sp = m_sp.w.l; m_wait_f = uint16_t(f); m_wait_at = now();
	};

#define GO do { if (__builtin_expect(left <= 0, 0)) goto stop; goto *label[o->kind]; } while (0)
#define NEXT do { left -= o->cycles; o++; GO; } while (0)
#define JUMP(to) do { const uint32_t to_ = (to); left -= o->cycles; if (to_ < o->pc) back(to_); o = ops + (to_ >= 0xc000 && m_fast_at[to_ - 0xc000] ? m_fast_at[to_ - 0xc000] : find_fast(uint16_t(to_))); GO; } while (0)
#define JUMPI do { if (o->imm < o->pc) back(o->imm); if (!o->target) const_cast<fast_op *>(o)->target = uint16_t(find_fast(o->imm)); o = ops + o->target; GO; } while (0)
	// M: how the operand is found. AT(), then RD and WR at a or after it
#define MEM(K, ...) L_##K: { constexpr int M = 0; __VA_ARGS__ } NEXT; L_##K##_X: { constexpr int M = 1; __VA_ARGS__ } NEXT; L_##K##_HL: { constexpr int M = 2; __VA_ARGS__ } NEXT;
#define AT (M == 1 ? o->x : M == 2 ? half(r, REG_HL) : address())
#define RD(at, pins) (M == 1 ? ram[at] : rd(at, pins))
#define WR(at, x) do { if (M == 1) put(at, x); else wr(at, x); } while (0)

stop:
	if (!look) { if (end - left >= until()) goto out; look = true; left -= FAR; }
	{
		const int64_t time = now(); look = false; limit(time);
		if (left <= 0) goto out;
		if ((m_EIR & 1) && (m_IL & 0xfff8)) { m_time = time; m_F = uint16_t(f); m_pc.d = m_addr = o->pc; check_interrupts(); noted(); f = m_F; r = m_intram + m_RBS * 8; o = ops + find_fast(m_pc.w.l); }
	}
	goto *label[o->kind];

L_GOTO: o = ops + o->target; goto *label[o->kind];
L_NOP: NEXT;
L_RET: m_sp.d += 2; v = rd((m_sp.d - 1) & 0xffff, 1); v |= rd(m_sp.w.l, 1) << 8; JUMP(v);
L_CALL: wr(m_sp.d - 1, o->next & 0xff); wr(m_sp.d, o->next >> 8); m_sp.d -= 2; left -= o->cycles; JUMPI;
L_JP: f |= J; left -= o->cycles; JUMPI;
L_JPR: f |= J; v = half(r, o->r); JUMP(v);
L_JPM: a = address(); v = rd(a, 1); v |= rd(uint16_t(a + 1), 1) << 8; f |= J; JUMP(v);
L_JCC: v = o->extra >> (f >> 4 & 15) & 1; f |= J; left -= o->cycles; if (v) { left -= 2; JUMPI; } o++; GO;
L_PUSH: v = half(r, o->r); wr(m_sp.d - 1, v & 0xff); wr(m_sp.d, v >> 8); m_sp.d -= 2; NEXT;
L_POP: m_sp.d += 2; v = rd((m_sp.d - 1) & 0xffff, 1); v |= rd(m_sp.w.l, 1) << 8; half(r, o->r, v); NEXT;
L_PUSHF: wr(m_sp.d, (f & 0xf0) | (m_RBS & 15)); m_sp.d -= 1; NEXT;
L_POPF: m_sp.d += 1; v = rd(m_sp.w.l, 1); f = v & 0xf0; m_RBS = v & 15; r = m_intram + m_RBS * 8; done = true; NEXT;
L_RETI:
	m_sp.d += 3; v = rd((m_sp.d - 2) & 0xffff, 1); v |= rd((m_sp.d - 1) & 0xffff, 1) << 8; a = rd(m_sp.w.l, 1); f = a & 0xf0; m_RBS = a & 15; r = m_intram + m_RBS * 8; m_EIR |= 1; noted(); JUMP(v);
L_BANK: m_RBS = o->r; r = m_intram + m_RBS * 8; done = true; f |= J; NEXT;
L_CLRCF: f = (f & ~uint32_t(C)) | J; NEXT;
L_SETCF: f = (f | C) & ~uint32_t(J); NEXT;
L_CPLCF: f = f & C ? (f & ~uint32_t(C)) | J : (f | C) & ~uint32_t(J); NEXT;
L_INC16: v = uint16_t(half(r, o->r) + 1); half(r, o->r, v); was(v); NEXT;
L_DEC16: v = uint16_t(half(r, o->r) - 1); half(r, o->r, v); down(v, 0xffff); NEXT;
L_LDI16: half(r, o->r, o->imm); f |= J; NEXT;
L_LDR16: half(r, o->r, half(r, o->s)); f |= J; NEXT;
L_ALUI16: v = alu<16>(o->s, half(r, o->r), o->imm, f); half(r, o->r, v); NEXT;
L_ALUR16: v = alu<16>(o->s, half(r, REG_WA), half(r, o->r), f); half(r, REG_WA, v); NEXT;
L_INC: v = uint8_t(r[o->r] + 1); r[o->r] = uint8_t(v); was(v); NEXT;
L_DEC: v = uint8_t(r[o->r] - 1); r[o->r] = uint8_t(v); down(v, 0xff); NEXT;
L_LDI: r[o->r] = uint8_t(o->imm); f |= J; NEXT;
L_LDR: v = r[o->s]; r[o->r] = uint8_t(v); zero(v); NEXT;
L_SHLC: a = r[o->r]; v = uint8_t(a << 1); r[o->r] = uint8_t(v); carry(a & 0x80, v); NEXT;
L_SHRC: a = r[o->r]; v = a >> 1; r[o->r] = uint8_t(v); carry(a & 1, v); NEXT;
L_ROLC: a = r[o->r]; v = uint8_t(a << 1 | (f >> 5 & 1)); r[o->r] = uint8_t(v); carry(a & 0x80, v); NEXT;
L_RORC: a = r[o->r]; v = a >> 1 | (f & C) << 2; r[o->r] = uint8_t(v); carry(a & 1, v); NEXT;
#define ALU_(K, n) L_##K: v = alu<8>(n, r[o->r], o->imm, f); r[o->r] = uint8_t(v); NEXT;
	ALU_(ALUI, 0) ALU_(ALUI_1, 1) ALU_(ALUI_2, 2) ALU_(ALUI_3, 3) ALU_(ALUI_4, 4) ALU_(ALUI_5, 5) ALU_(ALUI_6, 6) ALU_(ALUI_7, 7)
L_ALURG: v = alu<8>(o->s, r[o->r], r[o->x], f); r[o->r] = uint8_t(v); NEXT;
L_XCH: v = r[o->s]; a = r[o->r]; r[o->r] = uint8_t(v); r[o->s] = uint8_t(a); zero(v); NEXT;
L_RSETB: v = r[o->r]; was(v & o->s); r[o->r] = uint8_t(v | o->s); NEXT;
L_RCLRB: v = r[o->r]; was(v & o->s); r[o->r] = uint8_t(v & ~uint32_t(o->s)); NEXT;
L_RCPLB: v = r[o->r]; was(v & o->s); r[o->r] = uint8_t(v ^ o->s); NEXT;
L_RSTCB: v = r[o->r]; f |= J; r[o->r] = uint8_t(f & C ? v | o->s : v & ~uint32_t(o->s)); NEXT;
L_RXORB: flip(r[o->r] & o->s); NEXT;
L_RTSTB: test(r[o->r] & o->s); NEXT;
L_TSTP: v = rd(half(r, o->r), 1); test(v >> (r[o->s] & 7) & 1); NEXT;

	MEM(LDM16, a = AT; v = RD(a, 1); v |= RD(uint16_t(a + 1), 1) << 8; half(r, o->r, v); f |= J;)
	MEM(STM16, a = AT; v = half(r, o->r); WR(a, v & 0xff); WR(a + 1, v >> 8); f |= J;)
	MEM(STI16, a = AT; WR(a, o->imm & 0xff); WR(a + 1, o->imm >> 8); f |= J;)
	MEM(INCM, a = AT; v = uint8_t(RD(a, 1) + 1); was(v); WR(a, v);)
	MEM(DECM, a = AT; v = uint8_t(RD(a, 1) - 1); down(v, 0xff); WR(a, v);)
	MEM(LDM, a = AT; v = RD(a, 1); r[o->r] = uint8_t(v); zero(v);)
	MEM(STM, a = AT; v = r[o->r]; f |= J; WR(a, v);)
	MEM(STMZ, a = AT; v = r[o->r]; zero(v); WR(a, v);)
	MEM(STI, a = AT; f |= J; WR(a, o->imm);)
	MEM(MOVM, a = AT; v = RD(a, 1); f |= J; wr(o->imm, v);)
	MEM(MOVMZ, a = AT; v = RD(a, 1); zero(v); wr(o->imm, v);)
	MEM(MOVMH, a = AT; v = RD(a, 1); zero(v); wr(half(r, REG_HL), v);)
	MEM(ALUM, a = AT; v = alu<8>(o->s, r[REG_A], RD(a, 1), f); r[REG_A] = uint8_t(v);)
	MEM(ALUMI, a = AT; v = alu<8>(o->s, RD(a, o->s == 7), o->imm, f); if (o->s != 7) WR(a, v);)
	MEM(ALUMH, a = AT; v = RD(a, o->s == 7); v = alu<8>(o->s, v, rd(half(r, REG_HL), 1), f); if (o->s != 7) WR(a, v);)
	MEM(SETB, a = AT; v = RD(a, 0); was(v & o->s); WR(a, v | o->s);)
	MEM(CLRB, a = AT; v = RD(a, 0); was(v & o->s); WR(a, v & ~uint32_t(o->s));)
	MEM(CPLB, a = AT; v = RD(a, 0); was(v & o->s); WR(a, v ^ o->s);)
	MEM(STCB, a = AT; v = RD(a, 0); f |= J; WR(a, f & C ? v | o->s : v & ~uint32_t(o->s));)
	MEM(XORB, a = AT; v = RD(a, 1); flip(v & o->s);)
	MEM(TSTB, a = AT; v = RD(a, 1); test(v & o->s);)

L_SLOW:
	m_time = now(); m_F = uint16_t(f); m_done = done; m_pc.d = m_prvpc.d = m_addr = o->pc; m_tmppc = o->pc; m_cycles = 0; m_read_input_port = 1;
	decode();
	look = false; limit(m_time + (m_cycles ? m_cycles : 1)); f = m_F; done = m_done; r = m_intram + m_RBS * 8; v = uint16_t(m_addr);
	if (v < o->pc) back(v);
	look = true; left -= FAR; o = ops + find_fast(uint16_t(v)); GO;
out:
	m_time = end - left; m_pc.d = m_addr = o->pc; m_F = uint16_t(f); m_done = done;
}
