// SPDX-License-Identifier: GPL-3.0-or-later
// run_until's loop with every ROM address decoded once, for the instructions that the I/O board's program uses most. The rest, and every address that is not ROM, goes to
// decode(), MAME's code. What each does, flags included, is what MAME's functions do (tlcs870_ops*.cpp); bench/check_mcu_fast.cpp compares the two.
#include "tlcs870.h"
#include <algorithm>

namespace {
enum kind : uint8_t { NEW, SLOW, NOP, RET, CALL, JP, JPR, JCC, PUSH, POP, INC16, DEC16, LDI16, LDR16, LDM16, STM16, STI16, ALUI16, ALUR16,
	INC, DEC, INCM, DECM, LDI, LDR, LDM, STM, STMZ, STI, MOVM, MOVMZ, SHLC, SHRC, ROLC, RORC, ALUI, ALUM, ALURG, ALUMI, ALUMH, XCH,
	SETB, CLRB, CPLB, STCB, XORB, TSTB, RSETB, RCLRB, RCPLB, RSTCB, RXORB, RTSTB };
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

void tlcs870_device::decode_fast(uint16_t pc, fast_op &o)
{
	const uint8_t *p = m_rom; const auto at = [&](int n) { return p[uint16_t(pc + n)]; }; const auto word = [&](int n) { return uint16_t(at(n) | at(n + 1) << 8); };
	const uint8_t a = at(0); int len = 1; o = fast_op(); o.kind = SLOW; if (pc < 0xc000 || pc > 0xfff0) return;
	const auto is = [&](kind k, int cycles, int n) { o.kind = k; o.cycles = uint8_t(cycles); len = n; };
	const int r = a & 7;
	if (a == 0x00) is(NOP, 1, 1);
	else if (a == 0x05) is(RET, 6, 1);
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
	else if (a >= 0x70 && a < 0x78) { is(ALUI, 2, 2); o.s = r; o.imm = at(1); }
	else if (a >= 0x78 && a < 0x80) { is(ALUM, 4, 2); o.s = r; o.x = at(1); }
	else if (a >= 0x80 && a < 0xc0) { is(JCC, 2, 1); o.cond = taken[a & 0x20 ? 7 : 6]; o.imm = uint16_t(pc + 2 + ((a & 0x1f) ^ 0x10) - 0x10); }
	else if (a >= 0xd0 && a < 0xd8) { is(JCC, 2, 2); o.cond = taken[r]; o.imm = uint16_t(pc + 2 + int8_t(at(1))); }
	else if (a >= 0xd8 && a < 0xe0) { is(TSTB, 4, 2); o.x = at(1); o.s = uint8_t(1 << r); }
	else if (a == 0xfb) { is(JP, 4, 2); o.imm = uint16_t(pc + 2 + int8_t(at(1))); }
	else if (a == 0xfe) { is(JP, 4, 3); o.imm = word(1); }
	else if (a == 0xfc) { is(CALL, 6, 3); o.imm = word(1); }
	else if (a >= 0xe0 && a < 0xe8)
	{
		const int base = get_base_srcdst_cycles(r); int n = 1; if (r == 0 || r == 4) o.x = at(n++);
		const uint8_t b = at(n++); const int q = b & 7; o.mode = uint8_t(r); o.pc2 = uint16_t(pc + 2);
		if (b >= 0x14 && b < 0x18) { is(LDM16, base + 4, n); o.r = b & 3; }
		else if (b == 0x20 || b == 0x28) is(b & 8 ? DECM : INCM, base + 4, n);
		else if (b == 0x26) { o.imm = at(n); is(MOVM, base + 5, n + 1); }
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
		else if (b >= 0x70 && b < 0x78) { is(ALUI, 3, 3); o.r = r; o.s = uint8_t(q); o.imm = at(2); }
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
}

// From m_time to `end`, the time of the next timer or of run_until
void tlcs870_device::run_fast(int64_t t)
{
	int64_t end = std::min(t, std::min(m_tc2_at, m_sio_at)), time = m_time; uint16_t pc = m_pc.w.l; uint32_t f = m_F; uint8_t *r = m_intram + m_RBS * 8, *const ram = m_ram; bool done = m_done, look = true;
	// all but memory: the register can start a timer, ask for an interrupt or change the bank
	const auto rd = [&](uint32_t a, int pins) -> uint32_t
	{
		a &= 0xffff; if (a - 0x40 < 0x200 || a - 0xf80 < 0x80) return ram[a];
		if (a >= 0xc000) return m_rom[a];
		if (a >= 0x40) return 0;
		m_time = time; m_F = uint16_t(f); m_read_input_port = pins; done = look = true; return sfr_r(a);
	};
	const auto wr = [&](uint32_t a, uint32_t v)
	{
		a &= 0xffff; if (a - 0x40 < 0x200 || a - 0xf80 < 0x80) { done |= ram[a] != uint8_t(v); ram[a] = uint8_t(v); return; }
		if (a >= 0x40) return;
		m_time = time; m_F = uint16_t(f); done = true; sfr_w(a, uint8_t(v)); look = true; end = std::min(t, std::min(m_tc2_at, m_sio_at)); r = m_intram + m_RBS * 8;
	};
	const auto address = [&](const fast_op &o) -> uint32_t
	{
		uint32_t v;
		switch (o.mode)
		{
		case MODE_X: return o.x;
		case MODE_HL: return half(r, REG_HL);
		case 1: return uint16_t(o.pc2 + r[REG_A]);
		case 2: return half(r, REG_DE);
		case 4: return uint16_t(half(r, REG_HL) + o.x);
		case 5: return uint16_t(half(r, REG_HL) + r[REG_C]);
		case 6: v = half(r, REG_HL); half(r, REG_HL, v + 1); return v;
		default: v = uint16_t(half(r, REG_HL) - 1); half(r, REG_HL, v); return v;
		}
	};
	const auto zero = [&](uint32_t v) { f = (f & ~uint32_t(Z)) | J | (v ? 0 : Z); };
	const auto was = [&](uint32_t set) { f = (f & ~uint32_t(Z | J)) | (set ? 0 : Z | J); };
	const auto carry = [&](uint32_t c, uint32_t v) { f = (f & (H | 0xf)) | (c ? J | C : 0) | (v ? 0 : Z); };

	while (time < end)
	{
		if (look)
		{
			look = false;
			if ((m_EIR & 1) && (m_IL & 0xfff8)) { m_time = time; m_F = uint16_t(f); m_pc.d = m_addr = pc; check_interrupts(); pc = m_pc.w.l; done = look = true; f = m_F; r = m_intram + m_RBS * 8; end = std::min(t, std::min(m_tc2_at, m_sio_at)); }
		}
		fast_op slow, *at = &slow;
		if (pc >= 0xc000) { at = &m_fast[pc - 0xc000]; if (at->kind == NEW) decode_fast(pc, *at); } else slow.kind = SLOW;
		const fast_op &o = *at; uint16_t next = o.next; uint32_t a, v; int cycles = o.cycles;
		switch (o.kind)
		{
		case NOP: break;
		case RET: m_sp.d += 2; v = rd(m_sp.d - 1, 1); v |= rd(m_sp.d, 1) << 8; next = uint16_t(v); break;
		case CALL: wr(m_sp.d - 1, next & 0xff); wr(m_sp.d, next >> 8); m_sp.d -= 2; next = o.imm; break;
		case JP: next = o.imm; f |= J; break;
		case JPR: next = uint16_t(half(r, o.r)); f |= J; break;
		case JCC: if (o.cond >> (f >> 4 & 15) & 1) { next = o.imm; cycles += 2; } f |= J; break;
		case PUSH: v = half(r, o.r); wr(m_sp.d - 1, v & 0xff); wr(m_sp.d, v >> 8); m_sp.d -= 2; break;
		case POP: m_sp.d += 2; v = rd(m_sp.d - 1, 1); v |= rd(m_sp.d, 1) << 8; half(r, o.r, v); break;
		case INC16: v = uint16_t(half(r, o.r) + 1); half(r, o.r, v); was(v); break;
		case DEC16: v = uint16_t(half(r, o.r) - 1); half(r, o.r, v); f = (f & ~uint32_t(Z | J)) | (v ? 0 : Z) | (v == 0xffff ? J : 0); break;
		case LDI16: half(r, o.r, o.imm); f |= J; break;
		case LDR16: half(r, o.r, half(r, o.s)); f |= J; break;
		case LDM16: a = address(o); v = rd(a, 1); v |= rd(a + 1, 1) << 8; half(r, o.r, v); f |= J; break;
		case STM16: a = address(o); v = half(r, o.r); wr(a, v & 0xff); wr(a + 1, v >> 8); f |= J; break;
		case STI16: a = address(o); wr(a, o.imm & 0xff); wr(a + 1, o.imm >> 8); f |= J; break;
		case ALUI16: v = alu<16>(o.s, half(r, o.r), o.imm, f); half(r, o.r, v); break;
		case ALUR16: v = alu<16>(o.s, half(r, REG_WA), half(r, o.r), f); half(r, REG_WA, v); break;
		case INC: v = uint8_t(r[o.r] + 1); r[o.r] = uint8_t(v); was(v); break;
		case DEC: v = uint8_t(r[o.r] - 1); r[o.r] = uint8_t(v); f = (f & ~uint32_t(Z | J)) | (v ? 0 : Z) | (v == 0xff ? J : 0); break;
		case INCM: a = address(o); v = uint8_t(rd(a, 1) + 1); was(v); wr(a, v); break;
		case DECM: a = address(o); v = uint8_t(rd(a, 1) - 1); f = (f & ~uint32_t(Z | J)) | (v ? 0 : Z) | (v == 0xff ? J : 0); wr(a, v); break;
		case LDI: r[o.r] = uint8_t(o.imm); f |= J; break;
		case LDR: v = r[o.s]; r[o.r] = uint8_t(v); zero(v); break;
		case LDM: v = rd(address(o), 1); r[o.r] = uint8_t(v); zero(v); break;
		case STM: a = address(o); v = r[o.r]; f |= J; wr(a, v); break;
		case STMZ: a = address(o); v = r[o.r]; zero(v); wr(a, v); break;
		case STI: a = address(o); f |= J; wr(a, o.imm); break;
		case MOVM: v = rd(address(o), 1); f |= J; wr(o.imm, v); break;
		case MOVMZ: v = rd(address(o), 1); zero(v); wr(o.imm, v); break;
		case SHLC: a = r[o.r]; v = uint8_t(a << 1); r[o.r] = uint8_t(v); carry(a & 0x80, v); break;
		case SHRC: a = r[o.r]; v = a >> 1; r[o.r] = uint8_t(v); carry(a & 1, v); break;
		case ROLC: a = r[o.r]; v = uint8_t(a << 1 | (f >> 5 & 1)); r[o.r] = uint8_t(v); carry(a & 0x80, v); break;
		case RORC: a = r[o.r]; v = a >> 1 | (f & C) << 2; r[o.r] = uint8_t(v); carry(a & 1, v); break;
		case ALUI: v = alu<8>(o.s, r[o.r], o.imm, f); r[o.r] = uint8_t(v); break;
		case ALUM: a = address(o); v = alu<8>(o.s, r[REG_A], rd(a, 1), f); r[REG_A] = uint8_t(v); break;
		case ALURG: v = alu<8>(o.s, r[o.r], r[o.x], f); r[o.r] = uint8_t(v); break;
		case ALUMI: a = address(o); v = alu<8>(o.s, rd(a, o.s == 7), o.imm, f); if (o.s != 7) wr(a, v); break;
		case ALUMH: a = address(o); v = rd(a, o.s == 7); v = alu<8>(o.s, v, rd(half(r, REG_HL), 1), f); if (o.s != 7) wr(a, v); break;
		case XCH: v = r[o.s]; a = r[o.r]; r[o.r] = uint8_t(v); r[o.s] = uint8_t(a); zero(v); break;
		case SETB: a = address(o); v = rd(a, 0); was(v & o.s); wr(a, v | o.s); break;
		case CLRB: a = address(o); v = rd(a, 0); was(v & o.s); wr(a, v & ~uint32_t(o.s)); break;
		case CPLB: a = address(o); v = rd(a, 0); was(v & o.s); wr(a, v ^ o.s); break;
		case STCB: a = address(o); v = rd(a, 0); f |= J; wr(a, f & C ? v | o.s : v & ~uint32_t(o.s)); break;
		case XORB: v = rd(address(o), 1); f = (!(f & C) != !(v & o.s)) ? f | C | J : f & ~uint32_t(C | J); break;
		case TSTB: v = rd(address(o), 1); f = v & o.s ? (f | C) & ~uint32_t(J) : (f & ~uint32_t(C)) | J; break;
		case RSETB: v = r[o.r]; was(v & o.s); r[o.r] = uint8_t(v | o.s); break;
		case RCLRB: v = r[o.r]; was(v & o.s); r[o.r] = uint8_t(v & ~uint32_t(o.s)); break;
		case RCPLB: v = r[o.r]; was(v & o.s); r[o.r] = uint8_t(v ^ o.s); break;
		case RSTCB: v = r[o.r]; f |= J; r[o.r] = uint8_t(f & C ? v | o.s : v & ~uint32_t(o.s)); break;
		case RXORB: v = r[o.r]; f = (!(f & C) != !(v & o.s)) ? f | C | J : f & ~uint32_t(C | J); break;
		case RTSTB: v = r[o.r]; f = v & o.s ? (f | C) & ~uint32_t(J) : (f & ~uint32_t(C)) | J; break;
		default:
			m_time = time; m_F = uint16_t(f); m_done = done; m_pc.d = m_prvpc.d = m_addr = pc; m_tmppc = pc; m_cycles = 0; m_read_input_port = 1;
			decode();
			next = uint16_t(m_addr); cycles = m_cycles ? m_cycles : 1; f = m_F; done = m_done; r = m_intram + m_RBS * 8; look = true; end = std::min(t, std::min(m_tc2_at, m_sio_at));
			break;
		}
		time += cycles;
		if (next < pc)                      // as backwards()
		{
			uint64_t regs; memcpy(&regs, r, 8);
			if (!done && m_wait == next && m_wait_regs == regs && m_wait_sp == m_sp.w.l && m_wait_f == f && end > time) { const int64_t round = time - m_wait_at; time += (end - time) / round * round; }
			done = false; m_wait = next; m_wait_regs = regs; m_wait_sp = m_sp.w.l; m_wait_f = uint16_t(f); m_wait_at = time;
		}
		pc = next;
	}
	m_time = time; m_pc.d = m_addr = pc; m_F = uint16_t(f); m_done = done;
}
