// SPDX-License-Identifier: GPL-3.0-or-later
// execute_run as a recompiler, V33 to ARMv7. Included at the end of nec_core.cpp. Registers, flags, clocks and memory are as after execute_ref,
// MAME's own loop, at the end of every slice and at every I/O access.
//
// - A block is known by PS, ip and the prefetch count at its start, so its clocks are known when it is translated. Only word accesses at a dynamic
//   address differ, by its lowest bit: the odd case is in cold code, and goes on in another block if it leaves another prefetch count.
// - A block runs if the slice lasts until its last instruction. The end of a slice, interrupts and what is rare are left to MAME's functions.
// - Memory is the space's window. A write to a page with translated code asks whether it hits any; if so MAME's function does that instruction, and
//   every block is dropped. So are they when a bank changes.
// - Flags are kept in m_d, saved by each instruction as far as a later one, or an exit, can see them.

#if defined(__arm__) && defined(__linux__)
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <sys/mman.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

u8 *nec_space::share(size_t size)
{
	fd = memfd_create("sndram", 0); if (fd < 0 || ftruncate(fd, size)) return nullptr;
	void *p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0), *w = mmap(nullptr, 0x130000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED || w == MAP_FAILED) return nullptr;
	ram = (u8 *)p; win = (u8 *)(((uintptr_t)w + 0xffff) & ~(uintptr_t)0xffff); for (auto &b : bank) b = nullptr;
	return ram;
}
void nec_space::set_bank(int i, u8 *page)
{
	if (bank[i] == page) return;
	bank[i] = page; if (!win) return;
	for (int k = 0; k < (i ? 1 : 2); k++) if (mmap(win + (i + 16 * k) * 0x10000, 0x10000, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, page - ram) == MAP_FAILED) { perror("sound RAM"); abort(); }
	if (code_moved) code_moved();
}

#define F(f) ((int)offsetof(state, f))          // from st
struct v33_dyn
{
	typedef nec_common_device dev; typedef dev::dyn_state state;
	enum { C = 1, P = 2, A = 4, Z = 8, S = 16, O = 32, ALL = 63 };
	enum { r0, r1, r2, r3, G0, st = 12, lr = 14, pc = 15 };             // G0 + n: register n of the V33. st: m_d. lr: the clocks left at the block's start
	enum { EQ, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL_ };
	enum { AND, EOR, SUB, RSB, ADD, ADC, SBC, RSC, TST, TEQ, CMP, CMN, ORR, MOV, BIC, MVN };
	enum { LSL, LSR, ASR };
	enum { CODE = 1 << 20, ROOM = 1 << 15, MAXI = 24 };                 // CODE: bytes for what usually runs, and as many after it for the rest
	struct block { uint32_t *to; uint32_t need; };                      // to 0: MAME's function does the first instruction
	struct insn
	{
		uint8_t op, modrm, len, seg, grp; bool mem, word, store, end, noint, bail; uint16_t ip, next, disp; uint32_t imm;
		int clk, odd; bool reset;       // clocks; at an odd address; whether it empties the prefetch queue
		int def, use, live; int p, pn, po, at, cost, costo;      // prefetch count before, after, after the odd case; clocks before; its own, odd
		int least, most;                // a shift by CL: the counts it does here
		bool check, split;              // odd differs; it also leaves another prefetch count
	};

	dev &d; nec_space &m; uint32_t *base, *o, *oc, *enter_, *exit_, *hit_, *first; std::unordered_map<uint64_t, block> blocks; std::vector<uint32_t> bits; std::vector<std::function<void()>> cold;
	struct { uint64_t key; block *b; } recent[256];                     // before the hash table
	insn I[MAXI + 1]; int n; uint32_t ps; int seen = 0;                // seen: the flags seen after the instruction, its own or not
	int host = 0;               // host: the flags the ARM's own hold. 0, or 1: after a subtraction, 2: an addition, 3: no carry

	explicit v33_dyn(dev &x) : d(x), m(*x.m_program), bits(0x100000 / 32)
	{
		base = (uint32_t *)mmap(nullptr, 2 * CODE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (base == MAP_FAILED) { perror("V33 code"); abort(); }
		o = base;
		enter_ = o; w(0xe92d4ff0); sub(13, 13, 4); mov(st, r0); mov(r3, r1); w(0xe89c0ff0); ldr(lr, F(icount)); w(0xe12fff13);   // push {r4-r11, lr}; ldm st, {r4-r11}; bx r3
		exit_ = o; w(0xe88c0ff0); str(lr, F(icount)); str(r0, F(ip)); str(r1, F(prefetch)); str(r2, F(why)); add(13, 13, 4); w(0xe8bd8ff0);
		// r0: an address written to, r3: where to go back to. EQ: no translated code there
		hit_ = o; w(0xe92d500d | 1 << 4); call((void *)&hit); dpi(CMP, 1, r0, 0, 0); w(0xe8bd500d | 1 << 4); w(0xe12fff13);          // push/pop {r0, r2, r3, r4, r12, lr}
		first = o; clear(base, o);
		m.code_written = [this](offs_t a) { if (bits[a >> 5] >> (a & 31) & 1) { d.m_dyn_stats.hits++; flush(); } }; m.code_moved = [this] { flush(); };
		x.m_d.win = m.win; x.m_d.code = m.code - ((uintptr_t)m.win >> 8); flush();
	}
	~v33_dyn() { munmap(base, 2 * CODE); m.code_written = nullptr; m.code_moved = nullptr; memset(m.code, 0, sizeof m.code); }

	static void clear(uint32_t *a, uint32_t *b) { __builtin___clear_cache((char *)a, (char *)b); }
	void flush()
	{
		if (!blocks.empty()) d.m_dyn_stats.flushes++;
		blocks.clear(); for (auto &q : recent) q.key = ~0ull; std::fill(bits.begin(), bits.end(), 0); memset(m.code, 0, sizeof m.code); o = first; oc = base + CODE / 4;
		for (auto &j : d.m_d.jump) j.key = 1, j.to = nullptr; d.m_d.jump[1].key = 0;   // keys that do not belong where they are
	}
	// ---- called from translated code
	static uint32_t hit(uint32_t at)
	{
		v33_dyn &t = *s_now; const uint32_t a = (at - (uintptr_t)t.m.win) & 0xfffff; bool y = false;
		for (uint32_t k = a; k < a + 2; k++) y |= t.bits[(k & 0xfffff) >> 5] >> (k & 31) & 1;
		return y;
	}
	static uint64_t io(uint32_t kind, uint32_t port, uint32_t v)
	{
		dev &d = s_now->d; const uint64_t f = d.m_dyn_stats.flushes; 
		switch (kind) { case 0: v = d.io_read_byte(port); break; case 1: v = d.io_read_word(port); break; case 2: d.io_write_byte(port, v); break; default: d.io_write_word(port, v); }
		return v | uint64_t(d.m_pending_irq || f != d.m_dyn_stats.flushes) << 32;
	}
	// a / v for a quotient below 65536: the A9 has no divide instruction. The estimate is at most 1 off
	static uint32_t quotient(uint32_t a, uint32_t v)
	{
		uint32_t q = uint32_t(float(a) / float(v)); const int32_t r = a - q * v;
		if (r < 0) q--; else if (uint32_t(r) >= v) q++;
		return q;
	}
	static uint32_t divide(uint32_t kind, uint32_t v)                 // 0, with nothing changed: the quotient does not fit, or v is 0
	{
		uint32_t &aw = s_now->d.m_d.r[AW], &dw = s_now->d.m_d.r[DW]; if (!v) return 0;
		switch (kind)
		{
		case 0: { if (aw >> 8 >= v) return 0; const uint32_t q = quotient(aw, v); aw = q | (aw - q * v) << 8; return 1; }
		case 1: { const int32_t a = (int16_t)aw, w = (int8_t)v; const uint32_t m = a < 0 ? -a : a, n = w < 0 ? -w : w; if (m >> 7 >= n) return 0; const int32_t u = quotient(m, n), q = (a ^ w) < 0 ? -u : u; aw = (q & 0xff) | ((a - q * w) & 0xff) << 8; return 1; }
		case 2: { if (dw >= v) return 0; const uint32_t a = dw << 16 | aw, q = quotient(a, v); aw = q; dw = a - q * v; return 1; }
		default: { const int32_t a = dw << 16 | aw, w = (int16_t)v; const uint32_t m = a < 0 ? 0u - a : a, n = w < 0 ? -w : w; if (m >> 15 >= n) return 0; const int32_t u = quotient(m, n), q = (a ^ w) < 0 ? -u : u; aw = q & 0xffff; dw = (a - q * w) & 0xffff; return 1; }
		}
	}
	static v33_dyn *s_now;

	// ---- ARM
	void w(uint32_t x) { *o++ = x; }
	static int rot(uint32_t v) { for (int i = 0; i < 16; i++) { uint32_t x = i ? v << 2 * i | v >> (32 - 2 * i) : v; if (x < 256) return i << 8 | x; } return -1; }
	void dpi(int op, int s, int rn, int rd, uint32_t v, int cc = AL_) { const int r = rot(v); if (r < 0) abort(); w(cc << 28 | 1 << 25 | op << 21 | s << 20 | rn << 16 | rd << 12 | r); }
	void dp(int op, int s, int rn, int rd, int rm, int sh = LSL, int k = 0, int cc = AL_) { w(cc << 28 | op << 21 | s << 20 | rn << 16 | rd << 12 | (k & 31) << 7 | sh << 5 | rm); }
	void movw(int rd, uint32_t v) { if (rot(v) >= 0) dpi(MOV, 0, 0, rd, v); else { w(0xe3000000 | (v >> 12 & 15) << 16 | rd << 12 | (v & 0xfff)); if (v >> 16) w(0xe3400000 | v >> 28 << 16 | rd << 12 | (v >> 16 & 0xfff)); } }
	void mov(int rd, int rm, int sh = LSL, int k = 0) { if (rd != rm || k) dp(MOV, 0, 0, rd, rm, sh, k); }
	void add(int rd, int rn, uint32_t v) { dpi(ADD, 0, rn, rd, v); }
	void sub(int rd, int rn, uint32_t v) { if (v > 255) { dpi(SUB, 0, rn, rd, v & ~255u); rn = rd; v &= 255; } if (v || rd != rn) dpi(SUB, 0, rn, rd, v); }
	int off(const void *p) const { return (const u8 *)p - (const u8 *)&d.m_d; }
	static void range(int k, int most) { if (k > most || k < -most) abort(); }
	void ls(uint32_t x, int rt, int k) { range(k, 4095); w(x | (k >= 0) << 23 | st << 16 | rt << 12 | abs(k)); }
	void ldr(int rt, int k) { ls(0xe5100000, rt, k); }
	void str(int rt, int k) { ls(0xe5000000, rt, k); }
	void ldrb_st(int rt, const void *p) { ls(0xe5500000, rt, off(p)); }
	void strb_st(int rt, const void *p) { ls(0xe5400000, rt, off(p)); }
	void hst(uint32_t x, int rt, const void *p) { const int k = off(p); range(k, 255); w(x | (k >= 0) << 23 | st << 16 | rt << 12 | (abs(k) & 0xf0) << 4 | (abs(k) & 15)); }
	void ldrh_st(int rt, const void *p) { hst(0xe15000b0, rt, p); }
	void strh_st(int rt, const void *p) { hst(0xe14000b0, rt, p); }
	void ld(bool wd, int rt, int rn, int rm) { w((wd ? 0xe19000b0 : 0xe7d00000) | rn << 16 | rt << 12 | rm); }              // [rn, rm]
	void ld0(bool wd, int rt, int rn) { w((wd ? 0xe1d000b0 : 0xe5d00000) | rn << 16 | rt << 12); }
	void st0(bool wd, int rt, int rn) { w((wd ? 0xe1c000b0 : 0xe5c00000) | rn << 16 | rt << 12); }
	void uxth(int rd, int rm) { w(0xe6ff0070 | rd << 12 | rm); }
	void ubfx(int rd, int rm, int k, int l) { w(0xe7e00050 | (l - 1) << 16 | rd << 12 | k << 7 | rm); }
	void bfi(int rd, int rm, int k, int l) { w(0xe7c00010 | (k + l - 1) << 16 | rd << 12 | k << 7 | rm); }
	void mrs(int rd) { w(0xe10f0000 | rd << 12); }
	void msr(int rm) { w(0xe128f000 | rm); }
	uint32_t *b(int cc = AL_) { w(cc << 28 | 0x0a000000); return o - 1; }
	static void to(uint32_t *at, const uint32_t *t) { *at = (*at & 0xff000000) | ((t - at - 2) & 0xffffff); }
	void b(const uint32_t *t, int cc = AL_) { uint32_t *p = b(cc); to(p, t); }
	void call(void *f) { movw(r12_(), (uint32_t)(uintptr_t)f); w(0xe12fff30 | 12); }
	static int r12_() { return 12; }

	// ---- flags. All of these keep r0 and leave r1 and, where said, r2 changed
	void set_c(int cc) { dpi(MOV, 0, 0, r1, 0); dpi(MOV, 0, 0, r1, 1, cc); str(r1, F(c)); }
	void set_nzv(int live, int def) { if (!(live & (S | Z | O))) return; mrs(r1); if (O & ~def & seen) { ldr(r2, F(nzv)); ubfx(r2, r2, 28, 1); bfi(r1, r2, 28, 1); } str(r1, F(nzv)); }     // r2
	void set_o(int bit) { ldr(r2, F(nzv)); bfi(r2, bit, 28, 1); str(r2, F(nzv)); }                                                               // r2
	struct opd { int r; uint32_t v; };                                 // a register, or r < 0: the constant v
	static opd imm(uint32_t v) { return { -1, v }; }
	void dpx(int op, int s, int rn, int rd, opd y, int k) { if (y.r >= 0) dp(op, s, rn, rd, y.r, LSL, k); else if (rot(y.v << k) >= 0) dpi(op, s, rn, rd, y.v << k); else { movw(r1, y.v); dp(op, s, rn, rd, r1, LSL, k); } }
	// x op y to r3, the flags in live to m_d. x: not r1, r3. True: r3 has no bits above the operand's
	bool alu(int op, bool wd, int x, opd y, int live, bool aux0 = true)
	{
		const int k = wd ? 16 : 24; const uint32_t mask = wd ? 0xffff : 0xff; host = 0;
		if (op == 1 || op == 4 || op == 6)
		{
			dpx(op == 1 ? ORR : op == 4 ? AND : EOR, 0, x, r3, y, 0); if (!live) return wd;
			mov(r1, r3, LSL, k); dpi(CMP, 1, r1, 0, 0); if (live & P) str(r3, F(res)); set_nzv(live, ALL);
			if (live & (C | A)) { dpi(MOV, 0, 0, r1, 0); if (live & C) str(r1, F(c)); if ((live & A) && aux0) str(r1, F(aux)); }
			host = 1; return wd;
		}
		const bool minus = op == 3 || op == 5 || op == 7;
		if (op == 2 || op == 3)
		{
			// a + b + c is a - (~b) - (1 - c), and a borrow at bit 0 of the shifted operands is one at bit k
			ldr(r3, F(c)); if (op == 3) dpi(RSB, 1, r3, r3, 0); else dpi(CMP, 1, r3, 0, 1);
			mov(r3, x, LSL, k); bool inv = false;
			if (op == 2) { if (y.r >= 0) { dp(MVN, 0, 0, r1, y.r); y = { r1, 0 }; inv = true; } else y.v = ~y.v & mask; }
			dpx(SBC, 1, r3, r3, y, k); if (live & C) { if (y.r == r1) str(r1, F(aux)); set_c(op == 3 ? CC : CS); if (y.r == r1) ldr(r1, F(aux)); } mov(r3, r3, LSR, k);
			if (live & A) { if (y.r >= 0) { dp(EOR, 0, x, r1, y.r); dp(EOR, 0, r1, r1, r3); if (inv) dpi(EOR, 0, r1, r1, 0x10); }
				else { dp(EOR, 0, x, r1, r3); if ((op == 2 ? ~y.v : y.v) & 0x10) dpi(EOR, 0, r1, r1, 0x10); } str(r1, F(aux)); }
			if (live & P) str(r3, F(res));
			if (live & (S | Z | O)) { mrs(r1); dpi(BIC, 0, r1, r1, 1u << 30); dpi(CMP, 1, r3, 0, 0); dpi(ORR, 0, r1, r1, 1u << 30, EQ); str(r1, F(nzv)); }
			return true;
		}
		if (!live) { if (op != 7) dpx(minus ? SUB : ADD, 0, x, r3, y, 0); return false; }
		mov(r3, x, LSL, k); dpx(minus ? SUB : ADD, 1, r3, r3, y, k); mov(r3, r3, LSR, k);
		if (live & A) { if (y.r >= 0) { dp(EOR, 0, x, r1, y.r); dp(EOR, 0, r1, r1, r3); } else { dp(EOR, 0, x, r1, r3); if (y.v & 0x10) dpi(EOR, 0, r1, r1, 0x10); } str(r1, F(aux)); }
		if (live & P) str(r3, F(res));
		set_nzv(live, ALL); if (live & C) set_c(minus ? CC : CS); host = minus ? 1 : 2; return true;
	}
	void incdec(bool dec, bool wd, int x, int live)                    // to r3
	{
		const int k = wd ? 16 : 24; host = 0; if (!live) { dpi(dec ? SUB : ADD, 0, x, r3, 1); if (wd) uxth(r3, r3); return; }
		mov(r3, x, LSL, k); dpi(dec ? SUB : ADD, 1, r3, r3, 1u << k); mov(r3, r3, LSR, k); if (live & A) { dp(EOR, 0, x, r1, r3); str(r1, F(aux)); }
		if (live & P) str(r3, F(res)); set_nzv(live, ALL); host = 3;
	}
	void szp(bool wd, int live, int o_bit = -1)                        // of r3; the overflow flag stays, or is register o_bit. r2
	{
		host = 0; if (live & P) str(r3, F(res)); if (!(live & (S | Z | O))) return;
		if (o_bit >= 0 && (live & O)) set_o(o_bit);
		mov(r1, r3, LSL, wd ? 16 : 24); dpi(CMP, 1, r1, 0, 0); set_nzv(live, S | Z);
	}

	// ---- operands
	static int G(int i) { return G0 + i; }
	opd byte(int i, int tmp) { if (i < 4) return { G(i), 0 }; ubfx(tmp, G(i & 3), 8, 8); return { tmp, 0 }; }     // the bits above are not 0
	int ea(const insn &x)                                             // the offset: r0, or a register that holds it
	{
		static const int8_t a[8] = { 3, 3, 5, 5, 6, 7, 5, 3 }, i[8] = { 6, 7, 6, 7, -1, -1, -1, -1 }; const int k = x.modrm & 7;
		if (x.modrm < 0x40 && k == 6) { movw(r0, x.disp); return r0; }
		if (i[k] < 0 && !x.disp) return G(a[k]);
		int r = G(a[k]); if (i[k] >= 0) { dp(ADD, 0, r, r0, G(i[k])); r = r0; }
		if (x.disp) { const uint32_t neg = 0x10000 - x.disp; if (rot(x.disp) >= 0) dpi(ADD, 0, r, r0, x.disp); else if (rot(neg) >= 0) dpi(SUB, 0, r, r0, neg); else { movw(r1, x.disp); dp(ADD, 0, r, r0, r1); } }
		uxth(r0, r0); return r0;
	}
	int segment(const insn &x) const { if (x.seg != 0xff) return x.seg; const int k = x.modrm & 7; return k == 2 || k == 3 || (k == 6 && x.modrm >= 0x40) ? SS : DS0; }
	void odd(const insn &x, int r, bool copy) { if (!x.check || copy) return; dpi(TST, 1, r, 0, 1); host = 0; uint32_t *p = b(NE), *back = o; const int i = &x - I; cold.push_back([=] { odd_case(i, p, back); }); }
	void address(const insn &x, bool copy) { const int r = ea(x); odd(x, r, copy); ldr(r1, F(seg) + 4 * segment(x)); dp(ADD, 0, r1, r0, r); }                      // to r0, in the window
	void load(const insn &x, bool wd, int rt, bool copy) { const int r = ea(x); odd(x, r, copy); ldr(r1, F(seg) + 4 * segment(x)); ld(wd, rt, r1, r); }     // r0, r1
	void check(const insn &x)                                         // the page at r0 before a write: r1. r0, r2 and r3 stay
	{
		ldr(r1, F(code)); w(0xe7d00420 | r1 << 16 | r1 << 12 | r0); dpi(CMP, 1, r1, 0, 0); host = 0; uint32_t *p = b(NE), *back = o; const int i = &x - I;       // ldrb r1, [r1, r0, lsr #8]
		cold.push_back([=] {
			to(p, o); w(0xe92d0018); w(0xe28f3000); b(hit_); w(0xe8bd0018); b(back, EQ);                    // push {r3, r4}; add r3, pc, #0; ..; pop
			leave(I[i].ip, I[i].p, I[i].at, 1, i && I[i - 1].noint); });
	}
	void bail(const insn &x, int cc) { uint32_t *p = b(cc); host = 0; const int i = &x - I; cold.push_back([=] { to(p, o); leave(I[i].ip, I[i].p, I[i].at, 1, i && I[i - 1].noint); }); }
	// out to the dispatcher. why: 0, 1: MAME's function does the next instruction, or the branch to patch
	void leave(uint32_t ip, int p, int clocks, uint32_t why, bool noint)
	{
		if (noint) { dpi(MOV, 0, 0, r1, 1); strb_st(r1, &d.m_no_interrupt); }
		sub(lr, lr, clocks); movw(r0, ip); dpi(MOV, 0, 0, r1, p); movw(r2, why); b(exit_);
	}
	void edge(uint32_t ip, int p, int cc = AL_)                       // the clocks are off lr already
	{
		ip &= 0xffff; uint32_t *at = b(cc); const uint32_t s = d.m_edge_ps; auto f = blocks.find(key(s, ip, p));
		if (f != blocks.end() && f->second.to) { to(at, f->second.to); return; }
		cold.push_back([=] { to(at, o); leave(ip, p, 0, (uint32_t)(uintptr_t)at, false); });
	}
	static uint64_t key(uint32_t ps, uint32_t ip, int p) { return (uint64_t)p << 32 | ps << 16 | ip; }
	void jump()                                                       // to PS:r0, the prefetch queue empty
	{
		ldrh_st(r1, &d.m_sregs[PS]); dp(ORR, 0, r0, r3, r1, LSL, 16); dp(EOR, 0, r0, r2, r1); ubfx(r2, r2, 0, 10); dp(ADD, 0, st, r2, r2, LSL, 3);
		w(0xe5900000 | r2 << 16 | r1 << 12 | F(jump)); dp(CMP, 1, r1, 0, r3); w(0x05900000 | r2 << 16 | pc << 12 | (F(jump) + 4)); dpi(MOV, 0, 0, r1, 0); dpi(MOV, 0, 0, r2, 0); b(exit_);
	}
	void set_seg(int s, int r) { strh_st(r, &d.m_sregs[s]); ldr(r2, F(win)); dp(ADD, 0, r2, r2, r, LSL, 4); str(r2, F(seg) + 4 * s); }              // r2
	void stack(const insn &x, int k) { dpi(SUB, 0, G(SP), r2, k); uxth(r2, r2); ldr(r0, F(seg) + 4 * SS); dp(ADD, 0, r0, r0, r2); check(x); }             // the word k below SP: r0 its address, r2 SP then
	void pop(int rt) { ldr(r1, F(seg) + 4 * SS); if (rt == G(SP)) { ld(true, rt, r1, G(SP)); return; } ld(true, rt, r1, G(SP)); add(G(SP), G(SP), 2); uxth(G(SP), G(SP)); }
	void put(bool wd, int i, bool clean) { if (!wd) bfi(G(i & 3), r3, i & 4 ? 8 : 0, 8); else if (clean) mov(G(i), r3); else uxth(G(i), r3); }          // r3 to a register

	// ---- decoding: lengths, clocks and flags as in nec/necinstr.hxx. False: left to MAME's function
	bool decode(insn &x, uint32_t ip)
	{
		x = insn(); x.ip = ip; x.seg = 0xff; uint32_t a = (ps << 4) + ip; auto get = [&] { x.len++; return m.read_byte(a++ & 0xfffff); }; auto get2 = [&] { uint32_t v = get(); return v | get() << 8; };
		if (ip > 0xfff0) return false;
		uint8_t op = get(); int more = 0;
		if (op == 0x26 || op == 0x2e || op == 0x36 || op == 0x3e) { x.seg = op == 0x26 ? DS1 : op == 0x2e ? PS : op == 0x36 ? SS : DS0; more = 2; op = get(); }
		x.op = op; x.word = op & 1; bool rm = false;
		auto modrm = [&] {
			x.modrm = get(); x.mem = x.modrm < 0xc0; x.grp = x.modrm >> 3 & 7; rm = true; if (!x.mem) return;
			if (x.modrm < 0x40) { if ((x.modrm & 7) == 6) x.disp = get2(); } else if (x.modrm < 0x80) x.disp = (int8_t)get(); else x.disp = get2(); };
		auto clk = [&](int reg, int even, int od) { x.clk = x.odd = reg; if (x.mem) x.clk = even, x.odd = od; };
		const int alu = op >> 3;
		if (op < 0x40 && (op & 7) < 6)
		{
			if ((op & 7) < 4) { modrm(); const bool r = op & 2; if (alu == 7) clk(2, 6, x.word ? 8 : 6); else if (r) clk(2, 6, x.word ? 8 : 6); else clk(2, 7, x.word ? 11 : 7); x.store = x.mem && !r && alu != 7; }
			else { x.imm = x.word ? get2() : get(); clk(2, 0, 0); }
			x.def = ALL; if (alu == 2 || alu == 3) x.use = C;
		}
		else if (op >= 0x40 && op < 0x50) { clk(2, 0, 0); x.def = ALL & ~C; }
		else if ((op >= 0x50 && op < 0x58) || op == 0x06 || op == 0x0e || op == 0x16 || op == 0x1e) { if (more) return false; clk(3, 0, 0); x.store = true; }
		else if ((op >= 0x58 && op < 0x60) || op == 0x07 || op == 0x17 || op == 0x1f) { clk(5, 0, 0); x.noint = op == 0x17; }
		else if (op == 0x68) { x.imm = get2(); clk(5, 0, 0); x.store = true; }
		else if (op >= 0x70 && op < 0x80)
		{
			static const uint8_t use[8] = { O, C, Z, C | Z, S, P, S | O | Z, S | O | Z };
			x.imm = (int8_t)get(); clk(3, 0, 0); x.reset = x.end = true; x.use = use[op >> 1 & 7];
		}
		else if (op >= 0x80 && op < 0x84)
		{
			modrm(); x.imm = op == 0x81 ? get2() : op == 0x83 ? (uint16_t)(int8_t)get() : get(); if (x.grp == 7) clk(2, 6, x.word ? 8 : 6); else clk(2, 7, x.word ? 11 : 7);
			x.store = x.mem && x.grp != 7; x.def = ALL; if (x.grp == 2 || x.grp == 3) x.use = C;
		}
		else if (op == 0x84 || op == 0x85) { modrm(); clk(2, 6, x.word ? 8 : 6); x.def = ALL; }
		else if (op == 0x86 || op == 0x87) { modrm(); clk(3, 8, x.word ? 12 : 8); x.store = x.mem; }
		else if (op == 0x88 || op == 0x89) { modrm(); clk(2, 3, x.word ? 5 : 3); x.store = x.mem; }
		else if (op == 0x8a || op == 0x8b) { modrm(); clk(2, 5, x.word ? 7 : 5); }
		else if (op == 0x8c) { modrm(); if (x.grp > 3) return false; clk(2, 3, 5); x.word = true; x.store = x.mem; }
		else if (op == 0x8d) { modrm(); if (!x.mem) return false; clk(0, 2, 2); }
		else if (op == 0x8e) { modrm(); if (x.grp > 3 || x.grp == 1) return false; clk(2, 5, 7); x.word = true; x.noint = true; }
		else if (op >= 0x90 && op < 0x98) clk(3, 0, 0);
		else if (op == 0x98) clk(2, 0, 0);
		else if (op == 0x99) clk(4, 0, 0);
		else if (op == 0x9a) { x.imm = get2(); x.imm |= get2() << 16; x.mem = true; clk(0, 9, 13); x.mem = false; x.store = x.end = x.reset = true; }
		else if (op >= 0xa0 && op < 0xa4) { x.disp = get2(); const bool od = x.word && (x.disp & 1); clk(op < 0xa2 ? od ? 7 : 5 : od ? 5 : 3, 0, 0); x.store = op >= 0xa2; }
		else if (op == 0xa4 || op == 0xa5) { clk(x.word ? 10 : 6, 0, 0); x.store = true; }
		else if (op == 0xa8 || op == 0xa9) { x.imm = x.word ? get2() : get(); clk(2, 0, 0); x.def = ALL; }
		else if (op >= 0xaa && op < 0xae) { x.clk = 3; x.odd = x.word ? 5 : 3; x.store = op < 0xac; }
		else if (op >= 0xb0 && op < 0xc0) { x.word = op >= 0xb8; x.imm = x.word ? get2() : get(); clk(2, 0, 0); }
		else if (op == 0xc0 || op == 0xc1 || op == 0xd0 || op == 0xd1)
		{
			modrm(); x.imm = op < 0xd0 ? get() : 1; if (op >= 0xd0 && x.grp < 4) { clk(2, 7, 7); x.store = x.mem; x.def = C | O; if (x.grp > 1) x.use = C; }
			else if (x.grp < 4 || x.grp == 6 || !x.imm || x.imm > (x.word ? 16u : 8u)) return false;
			else {
			if (op < 0xd0) clk(2, 6, 6); else clk(2, 7, 7); x.clk += x.imm; x.odd += x.imm; x.store = x.mem; x.def = op < 0xd0 ? C | P | Z | S : C | P | Z | S | O; }
		}
		else if (op == 0xd2 || op == 0xd3) { modrm(); if (x.grp < 4 || x.grp == 6) return false; clk(2, 6, 6); x.store = x.mem; x.bail = true; x.def = C | P | Z | S; }      // and a clock a bit
		else if (op == 0xd7) clk(5, 0, 0);
		else if (op == 0xc2 || op == 0xc3) { if (op == 0xc2) x.imm = get2(); clk(10, 0, 0); x.end = x.reset = true; }
		else if (op == 0xca || op == 0xcb) { if (op == 0xca) x.imm = get2(); clk(16, 0, 0); x.end = x.reset = true; }
		else if (op == 0xc4 || op == 0xc5) { modrm(); if (!x.mem) return false; clk(0, 10, 14); }
		else if (op == 0xc6 || op == 0xc7) { modrm(); x.imm = x.word ? get2() : get(); clk(4, x.word ? 15 : 11, x.word ? 15 : 11); x.store = x.mem; }
		else if (op == 0xc9) clk(8, 0, 0);
		else if (op >= 0xe0 && op < 0xe4) { x.imm = (int8_t)get(); x.clk = x.odd = 6; x.end = true; if (op < 0xe2) x.use = Z; }          // 3 if it does not jump
		else if (op >= 0xe4 && op < 0xe8) { x.imm = get(); const bool od = x.word && (x.imm & 1); clk(op < 0xe6 ? od ? 7 : 5 : od ? 5 : 3, 0, 0); x.end = true; if (more) return false; }
		else if (op == 0xe8 || op == 0xe9) { x.imm = get2(); clk(op == 0xe8 ? 24 : 15, 0, 0); x.end = x.reset = true; x.store = op == 0xe8; }
		else if (op == 0xeb) { x.imm = (int8_t)get(); clk(12, 0, 0); x.end = true; }
		else if (op >= 0xec && op < 0xf0) { x.clk = op < 0xee ? 5 : 3; x.odd = x.clk + (x.word ? 2 : 0); x.end = true; if (more) return false; }
		else if (op == 0xf5) { clk(2, 0, 0); x.def = x.use = C; }
		else if (op == 0xf8 || op == 0xf9) { clk(2, 0, 0); x.def = C; }
		else if (op == 0xfa || op == 0xfc || op == 0xfd) clk(2, 0, 0);
		else if (op == 0xf6 || op == 0xf7)
		{
			modrm(); if (x.grp == 1) return false;
			if (!x.grp) { x.imm = x.word ? get2() : get(); clk(4, 11, 11); x.def = ALL & ~A; }
			else if (x.grp < 4) { clk(2, 16, 16); x.store = x.mem; if (x.grp == 3) x.def = C | S | Z | P; }
			else if (x.grp < 6) { if (x.word) clk(12, 16, 16); else clk(8, 12, 12); x.def = C | O; }
			else { if (x.grp == 6) { if (x.word) clk(19, 23, 23); else clk(11, 15, 15); } else if (x.word) clk(24, 28, 28); else clk(17, 20, 20); x.bail = true; }
		}
		else if (op == 0xfe) { modrm(); if (x.grp > 1) return false; clk(2, 7, 7); x.store = x.mem; x.def = ALL & ~C; }
		else if (op == 0xff)
		{
			modrm(); if (x.grp == 3 || x.grp == 5 || x.grp == 7) return false;
			if (x.grp < 2) { clk(2, 7, 7); x.store = x.mem; x.def = ALL & ~C; } else if (x.grp == 2) { clk(16, 20, 20); x.store = x.end = x.reset = true; }
			else if (x.grp == 4) { clk(13, 13, 13); x.end = x.reset = true; } else { clk(4, 4, 4); x.store = true; }
		}
		else return false;
		if (rm && x.mem && x.modrm < 0x40 && (x.modrm & 7) == 6 && x.clk != x.odd) { if (x.disp & 1) x.clk = x.odd; else x.odd = x.clk; }           // segments are even, so the address is known
		x.clk += more; x.odd += more; x.next = ip + x.len; return true;
	}
	static void prefetch(int &p, int bytes, int clocks, bool reset, int &cost)       // do_prefetch
	{
		int c = p - bytes, cur = clocks; cost = clocks;
		if (c < 0) { const int k = std::min(-c, std::max(cur - 1, 0)); cur -= k; cost += -c - k; c = 0; }
		if (reset) c = 0; else if (cur >= 1 && c < 6) c += std::min(cur, 6 - c);
		p = c;
	}

	// ---- one instruction. copy: the odd case, in cold code; live is then every flag
	void emit(const insn &x, int live, bool copy)
	{
		const uint8_t op = x.op; const int total = x.at + (copy ? x.costo : x.cost), pn = copy ? x.po : x.pn, reg = x.modrm >> 3 & 7, rm = x.modrm & 7; const bool wd = x.word; seen = live; live &= x.def;
		// the r/m operand in a register: t if it has to be loaded, its address in r0 if it is written
		auto get = [&](int t) { if (!x.mem) { if (wd) return G(rm); return byte(rm, t).r; } if (!x.store) load(x, wd, t, copy); else { address(x, copy); check(x); ld0(wd, t, r0); } return t; };
		auto back = [&](bool clean) { if (x.mem) st0(wd, r3, r0); else put(wd, rm, clean); };
		if (op < 0x40 && (op & 7) < 6)
		{
			const int f = op >> 3, k = op & 7;
			if (k < 2) { const int a = get(r2); const opd y = wd ? opd{ G(reg), 0 } : byte(reg, r1); const bool c = alu(f, wd, a, y, live); if (f != 7) back(c); }
			else if (k < 4) { const int y = get(r1); const int a = wd ? G(reg) : byte(reg, r2).r; const bool c = alu(f, wd, a, { y, 0 }, live); if (f != 7) put(wd, reg, c); }
			else { const bool c = alu(f, wd, G(0), imm(x.imm), live); if (f != 7) put(wd, 0, c); }
		}
		else if (op >= 0x40 && op < 0x50) { incdec(op & 8, true, G(rm_(op)), live); mov(G(rm_(op)), r3); }
		else if (op >= 0x50 && op < 0x58) { stack(x, 2); if ((op & 7) == SP) mov(G(SP), r2); st0(true, G(op & 7), r0); mov(G(SP), r2); }
		else if (op == 0x06 || op == 0x0e || op == 0x16 || op == 0x1e) { stack(x, 2); ldrh_st(r1, &d.m_sregs[op >> 3]); st0(true, r1, r0); mov(G(SP), r2); }
		else if (op >= 0x58 && op < 0x60) pop(G(op & 7));
		else if (op == 0x07 || op == 0x17 || op == 0x1f) { pop(r3); set_seg(op >> 3, r3); }
		else if (op == 0x68) { stack(x, 2); movw(r1, x.imm); st0(true, r1, r0); mov(G(SP), r2); }
		else if (op >= 0x70 && op < 0x80) { sub(lr, lr, total); const uint32_t yes = x.next + x.imm; cond(op & 15, yes); edge(x.next, 0); }
		else if (op >= 0x80 && op < 0x84) { const int a = get(r2); const bool c = alu(x.grp, wd, a, imm(x.imm), live); if (x.grp != 7) back(c); }
		else if (op == 0x84 || op == 0x85) { const int a = get(r2); alu(4, wd, a, wd ? opd{ G(reg), 0 } : byte(reg, r1), live); }
		else if (op == 0x86 || op == 0x87)
		{
			const int a = get(r2); if (wd) { mov(r3, G(reg)); if (a != r2) mov(r2, a); back(true); mov(G(reg), r2); }
			else { mov(r2, a); mov(r3, byte(reg, r3).r); back(true); bfi(G(reg & 3), r2, reg & 4 ? 8 : 0, 8); }
		}
		else if (op == 0x88 || op == 0x89)
		{
			if (x.mem) { address(x, copy); check(x); st0(wd, wd ? G(reg) : byte(reg, r1).r, r0); }
			else if (wd) mov(G(rm), G(reg)); else { mov(r3, byte(reg, r3).r); put(false, rm, true); }
		}
		else if (op == 0x8a || op == 0x8b) { if (wd && x.mem) load(x, true, G(reg), copy); else { mov(r3, get(r3)); put(wd, reg, true); } }
		else if (op == 0x8c) { if (x.mem) { address(x, copy); check(x); ldrh_st(r1, &d.m_sregs[x.grp]); st0(true, r1, r0); } else ldrh_st(G(rm), &d.m_sregs[x.grp]); }
		else if (op == 0x8d) mov(G(reg), ea(x));
		else if (op == 0x8e) set_seg(x.grp, get(r3));
		else if (op > 0x90 && op < 0x98) { mov(r3, G(op & 7)); mov(G(op & 7), G(0)); mov(G(0), r3); }
		else if (op == 0x90) {}
		else if (op == 0x98) { w(0xe6af0070 | r3 << 12 | G(0)); uxth(G(0), r3); }                                         // sxtb
		else if (op == 0x99) { mov(r3, G(0), LSL, 16); mov(r3, r3, ASR, 31); uxth(G(DW), r3); }
		else if (op == 0x9a)
		{
			odd(x, G(SP), copy); stack(x, 2); stack(x, 4); movw(r1, x.next); st0(true, r1, r0); dpi(SUB, 0, G(SP), r3, 2); uxth(r3, r3); ldr(r0, F(seg) + 4 * SS); ldrh_st(r1, &d.m_sregs[PS]);
			w(0xe18000b0 | r0 << 16 | r1 << 12 | r3); mov(G(SP), r2); movw(r3, x.imm >> 16); set_seg(PS, r3); sub(lr, lr, total); d.m_edge_ps = x.imm >> 16; edge(x.imm & 0xffff, 0); d.m_edge_ps = ps;
		}
		else if (op >= 0xa0 && op < 0xa4)
		{
			movw(r0, x.disp); ldr(r1, F(seg) + 4 * (x.seg != 0xff ? x.seg : (int)DS0)); if (op < 0xa2) { if (wd) ld(true, G(0), r1, r0); else { ld(false, r3, r1, r0); put(false, 0, true); } }
			else { dp(ADD, 0, r1, r0, r0); check(x); st0(wd, G(0), r0); }
		}
		else if (op == 0xa4 || op == 0xa5 || (op >= 0xaa && op < 0xae))
		{
			const bool from = op < 0xaa || op >= 0xac, into = op < 0xac;
			if (op >= 0xaa) odd(x, G(into ? IY : IX), copy);
			if (into) { ldr(r1, F(seg) + 4 * DS1); dp(ADD, 0, r1, r0, G(IY)); check(x); }
			if (from) { ldr(r1, F(seg) + 4 * (x.seg != 0xff ? x.seg : (int)DS0)); ld(wd, r3, r1, G(IX)); }
			if (into) st0(wd, from ? (int)r3 : G(0), r0); else put(wd, 0, true);
			ldrb_st(r1, &d.m_DF); mov(r1, r1, LSL, wd ? 2 : 1); dpi(RSB, 0, r1, r1, wd ? 2 : 1);
			if (into) { dp(ADD, 0, G(IY), G(IY), r1); uxth(G(IY), G(IY)); } if (from) { dp(ADD, 0, G(IX), G(IX), r1); uxth(G(IX), G(IX)); }
		}
		else if (op == 0xa8 || op == 0xa9) alu(4, wd, G(0), imm(x.imm), live);
		else if (op >= 0xb0 && op < 0xc0) { if (wd) movw(G(op & 7), x.imm); else { movw(r3, x.imm); put(false, op & 7, true); } }
		else if (op == 0xc0 || op == 0xc1 || op == 0xd0 || op == 0xd1)
		{
			int a = get(r2); const int k = x.imm, sz = wd ? 16 : 8; if (!x.mem && !wd && rm < 4) { w(0xe6ef0070 | r2 << 12 | a); a = r2; } host = 0;      // uxtb
			if (x.grp < 4)                                              // rotates
			{
				if (x.grp & 1) { if (x.grp == 1) ubfx(r1, a, 0, 1); else ldr(r1, F(c)); mov(r3, a, LSR, 1); dp(ORR, 0, r3, r3, r1, LSL, sz - 1); }
				else { if (!x.grp) ubfx(r1, a, sz - 1, 1); else ldr(r1, F(c)); dp(ORR, 0, r1, r3, a, LSL, 1); ubfx(r3, r3, 0, sz); }
				if (live & C) { ubfx(r1, a, x.grp & 1 ? 0 : sz - 1, 1); str(r1, F(c)); } if (live & O) { dp(EOR, 0, a, r1, r3); ubfx(r1, r1, sz - 1, 1); set_o(r1); }
				back(true); return;
			}
			if (x.grp == 4) { mov(r3, a, LSL, k); if (live & C) { ubfx(r1, r3, sz, 1); str(r1, F(c)); } ubfx(r3, r3, 0, sz); }
			else
			{
				if (x.grp == 7) { w((wd ? 0xe6bf0070 : 0xe6af0070) | r3 << 12 | a); } const int s = x.grp == 7 ? (int)r3 : a;
				if (live & C) { ubfx(r1, s, k - 1, 1); str(r1, F(c)); } mov(r3, s, x.grp == 7 ? ASR : LSR, k); if (x.grp == 7) ubfx(r3, r3, 0, sz);
			}
			int bit = -1; if (live & O) { if (x.grp == 7) dpi(MOV, 0, 0, r1, 0); else { dp(EOR, 0, a, r1, r3); ubfx(r1, r1, sz - 1, 1); } bit = r1; }
			szp(wd, live, bit); back(true);
		}
		else if (op == 0xd2 || op == 0xd3)
		{
			const int sz = wd ? 16 : 8; w(0xe6ef0070 | r1 << 12 | G(CW)); dpi(SUB, 0, r1, r1, x.least); dpi(CMP, 1, r1, 0, x.most - x.least); bail(x, HI);      // uxtb
			int a = get(r2); if (!x.mem && !wd && rm < 4) { w(0xe6ef0070 | r2 << 12 | a); a = r2; } auto by = [&](int rd, int m_, int sh) { w(0xe1a00010 | rd << 12 | G(CW) << 8 | sh << 5 | m_); };
			if (x.grp == 4) { by(r3, a, LSL); if (live & C) { ubfx(r1, r3, sz, 1); str(r1, F(c)); } }
			else
			{
				if (x.grp == 7) { w((wd ? 0xe6bf0070 : 0xe6af0070) | r2 << 12 | a); a = r2; } const int sh = x.grp == 7 ? ASR : LSR;
				if (live & C) { mov(r1, a, LSL, 1); by(r1, r1, sh); dpi(AND, 0, r1, r1, 1); str(r1, F(c)); } by(r3, a, sh);
			}
			ubfx(r3, r3, 0, sz); w(0xe6ef0070 | r1 << 12 | G(CW)); dp(SUB, 0, lr, lr, r1); szp(wd, live); back(true);
		}
		else if (op == 0xd7) { w(0xe6ef0070 | r0 << 12 | G(0)); dp(ADD, 0, r0, r0, G(BW)); uxth(r0, r0); ldr(r1, F(seg) + 4 * (x.seg != 0xff ? x.seg : (int)DS0)); ld(false, r3, r1, r0); put(false, 0, true); }
		else if (op == 0xc2 || op == 0xc3 || op == 0xca || op == 0xcb)
		{
			pop(r0); if (op >= 0xca) { ldr(r1, F(seg) + 4 * SS); ld(true, r3, r1, G(SP)); add(G(SP), G(SP), 2); uxth(G(SP), G(SP)); set_seg(PS, r3); }
			if (x.imm) { movw(r1, x.imm); dp(ADD, 0, G(SP), G(SP), r1); uxth(G(SP), G(SP)); } sub(lr, lr, total); jump();
		}
		else if (op == 0xc4 || op == 0xc5) { address(x, copy); ld0(true, r3, r0); add(r1, r0, 2); bfi(r0, r1, 0, 16); ld0(true, r1, r0); mov(G(reg), r3); set_seg(op == 0xc4 ? (int)DS1 : (int)DS0, r1); }
		else if (op == 0xc6 || op == 0xc7) { if (x.mem) { address(x, copy); check(x); } movw(r3, x.imm); back(true); }
		else if (op == 0xc9) { mov(G(SP), G(BP)); pop(G(BP)); }
		else if (op >= 0xe0 && op < 0xe4)
		{
			if (op != 0xe3) { sub(G(CW), G(CW), 1); uxth(G(CW), G(CW)); } uint32_t *no = nullptr; int c = 0; prefetch_no(x, c); const int pno = p_no;
			if (op < 0xe2) { ldr(r3, F(nzv)); dpi(TST, 1, r3, 0, 1u << 30); no = b(op == 0xe0 ? NE : EQ); }
			dpi(CMP, 1, G(CW), 0, 0); uint32_t *no2 = b(op == 0xe3 ? NE : EQ); sub(lr, lr, total); edge(x.next + x.imm, pn);
			to(no2, o); if (no) to(no, o); sub(lr, lr, x.at + c); edge(x.next, pno);
		}
		else if ((op >= 0xe4 && op < 0xe8) || (op >= 0xec && op < 0xf0))
		{
			const bool fixed = op < 0xe8, out = op & 2; if (!fixed) odd(x, G(DW), copy);
			sub(r3, lr, x.at); str(r3, off(&d.m_icount)); if (fixed) movw(r1, x.imm); else mov(r1, G(DW)); if (out) { if (wd) mov(r2, G(0)); else w(0xe6ef0070 | r2 << 12 | G(0)); }
			dpi(MOV, 0, 0, r0, (out ? 2 : 0) + wd); w(0xe92d5000); call((void *)&io); w(0xe8bd5000);                      // push/pop {r12, lr}
			if (!out) { if (wd) uxth(G(0), r0); else bfi(G(0), r0, 0, 8); }
			ldr(lr, off(&d.m_icount)); sub(lr, lr, copy ? x.costo : x.cost); dpi(CMP, 1, r1, 0, 0); uint32_t *p = b(NE); cold.push_back([=] { to(p, o); leave(x_next(x), pn, 0, 0, false); }); edge(x.next, pn);
		}
		else if (op == 0xe8) { stack(x, 2); movw(r1, x.next); st0(true, r1, r0); mov(G(SP), r2); sub(lr, lr, total); edge(x.next + x.imm, 0); }
		else if (op == 0xe9 || op == 0xeb) { sub(lr, lr, total); edge(x.next + x.imm, pn); }
		else if (op == 0xf5) { if (live) { ldr(r1, F(c)); dpi(EOR, 0, r1, r1, 1); str(r1, F(c)); } host = 0; }
		else if (op == 0xf8 || op == 0xf9) { if (live) { dpi(MOV, 0, 0, r1, op & 1); str(r1, F(c)); } host = 0; }
		else if (op == 0xfa || op == 0xfc || op == 0xfd) { dpi(MOV, 0, 0, r1, op == 0xfd); strb_st(r1, op == 0xfa ? &d.m_IF : &d.m_DF); }
		else if (op == 0xf6 || op == 0xf7)
		{
			int a = get(r2);
			if (!x.grp) alu(4, wd, a, imm(x.imm), live, false);
			else if (x.grp > 5)
			{
				str(G(0), F(r) + 4 * AW); if (wd) { str(G(DW), F(r) + 4 * DW); mov(r1, a); } else w(0xe6ef0070 | r1 << 12 | a);
				dpi(MOV, 0, 0, r0, x.grp - 6 + 2 * wd); w(0xe92d5000); call((void *)&divide); w(0xe8bd5000); dpi(CMP, 1, r0, 0, 0); bail(x, EQ);
				ldr(G(0), F(r) + 4 * AW); if (wd) ldr(G(DW), F(r) + 4 * DW);
			}
			else if (x.grp == 2) { dp(MVN, 0, 0, r3, a); back(false); }
			else if (x.grp == 3)
			{
				dpi(RSB, 0, a, r3, 0); ubfx(r3, r3, 0, wd ? 16 : 8); host = 0; if (live & C) { dpi(CMP, 1, r3, 0, 0); set_c(NE); } szp(wd, live); back(true);
			}
			else
			{
				if (wd) w(x.grp == 4 ? 0xe0000090 | r3 << 16 | G(0) << 8 | a : 0xe1600080 | r3 << 16 | G(0) << 8 | a);                     // mul, smulbb
				else { const uint32_t ext = x.grp == 4 ? 0xe6ef0070 : 0xe6af0070; w(ext | r1 << 12 | a); w(ext | r3 << 12 | G(0)); w(0xe0000090 | r3 << 16 | r3 << 8 | r1); }
				uxth(G(0), r3); host = 0; if (wd) mov(G(DW), r3, LSR, 16);
				if (live) { if (wd) dpi(CMP, 1, G(DW), 0, 0); else dpi(TST, 1, r3, 0, 0xff00); dpi(MOV, 0, 0, r1, 0); dpi(MOV, 0, 0, r1, 1, NE); if (live & C) str(r1, F(c)); if (live & O) set_o(r1); }
			}
		}
		else if (op == 0xfe || (op == 0xff && x.grp < 2)) { const int a = get(r2); incdec(x.grp, wd, a, live); back(true); }
		else if (op == 0xff && x.grp == 6) { const int a = near_operand(x, r3); if (a != r3) mov(r3, a); stack(x, 2); st0(true, r3, r0); mov(G(SP), r2); }
		else if (op == 0xff && x.grp == 2)
		{
			const int a = near_operand(x, r3); if (a != r3) mov(r3, a); stack(x, 2); movw(r1, x.next); st0(true, r1, r0); mov(G(SP), r2); mov(r0, r3); sub(lr, lr, total); jump();
		}
		else if (op == 0xff) { const int a = near_operand(x, r0); if (a != r0) mov(r0, a); sub(lr, lr, total); jump(); }
		else abort();
	}
	static int rm_(int op) { return op & 7; }
	static uint16_t x_next(const insn &x) { return x.next; }
	int near_operand(const insn &x, int t) { if (!x.mem) return G(x.modrm & 7); const int r = ea(x); ldr(r1, F(seg) + 4 * segment(x)); ld(true, t, r1, r); return t; }
	int p_no = 0;
	void prefetch_no(const insn &x, int &c) { p_no = x.p; prefetch(p_no, x.len, x.clk - 3, false, c); }
	// the conditions as MAME has them: JL needs a result that is not zero, JGE holds for zero
	void cond(int cc, uint32_t to_)
	{
		const int t = cc >> 1; const bool no = cc & 1; auto go = [&](int c) { edge(to_, 0, c); };
		if (t == 5) { ldr(r3, F(res)); dp(EOR, 0, r3, r3, r3, LSR, 4); dpi(AND, 0, r3, r3, 15); movw(r1, 0x6996); w(0xe1a00030 | r1 << 12 | r3 << 8 | r1); dpi(TST, 1, r1, 0, 1); go(no ? NE : EQ); return; }      // lsr r1, r1, r3
		if (t == 1) { if (host == 1) go(no ? CS : CC); else if (host == 2) go(no ? CC : CS); else { ldr(r3, F(c)); dpi(CMP, 1, r3, 0, 0); go(no ? EQ : NE); } return; }
		if (t == 3)
		{
			if (host == 1) { go(no ? HI : LS); return; }
			ldr(r3, F(nzv)); ldr(r1, F(c)); dpi(AND, 0, r3, r3, 1u << 30); dp(ORR, 1, r3, r3, r1); go(no ? EQ : NE); return;
		}
		if (!host) { ldr(r3, F(nzv)); msr(r3); }
		switch (t)
		{
		case 0: go(no ? VC : VS); break;
		case 2: go(no ? NE : EQ); break;
		case 4: go(no ? PL : MI); break;
		case 6: if (host == 1) go(no ? GE : LT); else if (no) { go(EQ); go(GE); } else { uint32_t *p = b(EQ); go(LT); to(p, o); } break;
		case 7: go(no ? GT : LE); break;
		}
	}
	void odd_case(int i, uint32_t *p, uint32_t *back)
	{
		const insn &x = I[i]; to(p, o); if (!x.split) { sub(lr, lr, x.costo - x.cost); b(back); return; }
		host = 0; emit(x, ALL, true); if (x.end) return;
		if (x.noint) leave(x.next, x.po, x.at + x.costo, 0, true); else { sub(lr, lr, x.at + x.costo); edge(x.next, x.po); }
	}

	block &translate(uint32_t ps_, uint32_t ip, int p)
	{
		if ((o - base) * 4 > CODE - ROOM || (oc - base) * 4 > 2 * CODE - ROOM) flush();
		ps = d.m_edge_ps = ps_; n = 0; int at = 0, extra = 0; bool other = false; uint32_t need = 1; const uint64_t k = key(ps, ip, p);
		for (;;)
		{
			insn &x = I[n]; if (!decode(x, ip)) { other = true; break; }
			x.p = x.pn = x.po = p; x.at = at;
			if ((x.op & 0xfe) == 0xd2)
			{
				const int most = x.word ? 16 : 8; int c, full; prefetch(x.pn, x.len, x.clk + most, false, full); x.cost = x.costo = full - most; x.po = x.pn; x.least = x.most = most; extra += most;
				while (x.least > 1) { int q = p; prefetch(q, x.len, x.clk + x.least - 1, false, c); if (q != x.pn || c != x.cost + x.least - 1) break; x.least--; }
			}
			else { prefetch(x.pn, x.len, x.clk, x.reset, x.cost); prefetch(x.po, x.len, x.odd, x.reset, x.costo); }
			x.check = x.clk != x.odd && (x.cost != x.costo || x.pn != x.po); x.split = x.check && (x.pn != x.po || x.end || x.store);
			need = at + extra + 1; at += x.cost; p = x.pn; ip = x.next; if (x.check && !x.split) extra += x.costo - x.cost; n++;
			if (x.end || ((n >= MAXI - 1 || at > 160) && !x.noint) || n == MAXI) break;
		}
		d.m_dyn_stats.blocks++; if (!n) return blocks[k] = { nullptr, 0 };
		// which flags are seen after each: by a later one, by an exit
		int live = ALL; for (int i = n - 1; i >= 0; i--) { insn &x = I[i]; x.live = live; live = ((x.split ? (int)ALL : live) & ~x.def) | x.use; if (x.store || x.bail) live = ALL; }
		cold.clear(); host = 0; uint32_t *start = o, *cold0 = oc; dpi(CMP, 1, lr, 0, round_up(need)); uint32_t *low = b(LT); cold.push_back([=] { to(low, o); leave(I[0].ip, I[0].p, 0, 0, false); });
		for (int i = 0; i < n; i++) emit(I[i], I[i].live, false);
		if (!I[n - 1].end) { if (other || I[n - 1].noint) leave(ip, p, at, other, I[n - 1].noint); else { sub(lr, lr, at); edge(ip, p); } }
		uint32_t *hot = o; o = oc; for (size_t i = 0; i < cold.size(); i++) { auto g = cold[i]; g(); } oc = o; o = hot;
		if ((o - base) * 4 > CODE || (oc - base) * 4 > 2 * CODE) abort();
		clear(start, o); clear(cold0, oc); d.m_dyn_stats.bytes += (o - start) * 4; d.m_dyn_stats.cold += (oc - cold0) * 4;
		// mark the code, in every bank that shows the same page
		for (int i = 0; i < n; i++) for (int j = 0; j < I[i].len; j++)
		{
			const uint32_t a = ((ps << 4) + I[i].ip + j) & 0xfffff;
			for (int q = 0; q < 16; q++) if (m.bank[q] == m.bank[a >> 16]) { const uint32_t c = q << 16 | (a & 0xffff); bits[c >> 5] |= 1u << (c & 31); m.code[c >> 8] = 1; const uint32_t before = (c - 1) & 0xfffff; m.code[before >> 8] = 1; if (c < 0x10000) m.code[0x1000 | c >> 8] = 1; if (before < 0x10000) m.code[0x1000 | before >> 8] = 1; }
		}
		return blocks[k] = { start, round_up(need) };
	}
	static uint32_t round_up(uint32_t v) { while (rot(v) < 0) v++; return v; }
};
v33_dyn *v33_dyn::s_now;

int nec_common_device::execute_dyn(int cycles)
{
	if (!m_dynarec) m_dynarec = new v33_dyn(*this);
	v33_dyn &t = *m_dynarec; v33_dyn::s_now = &t; dyn_state &s = m_d;
	m_slice = m_icount = cycles; if (m_halted) { m_icount = 0; return cycles; }
	m_dyn_stats.runs++; uint32_t *patch = nullptr; uint64_t patch_f = 0;
	while (m_icount > 0)
	{
		if ((m_pending_irq && (m_IF || (m_pending_irq & NMI_IRQ))) || m_no_interrupt || m_rep_params || m_xa || !m_MF) { step_ref(); patch = nullptr; continue; }
		const uint64_t k = v33_dyn::key(Sreg(PS), m_ip, m_prefetch_count); auto &q = t.recent[(m_ip ^ m_ip >> 8 ^ m_prefetch_count << 5) & 255]; v33_dyn::block *b = q.b;
		if (q.key != k) { auto f = t.blocks.find(k); b = f != t.blocks.end() ? &f->second : &t.translate(Sreg(PS), m_ip, m_prefetch_count); q.key = k; q.b = b; }
		if (!b->to) { m_dyn_stats.steps++; m_dyn_stats.step_op[m_program->read_byte((PC()) & 0xfffff)]++; step_ref(); patch = nullptr; continue; }
		if (patch && patch_f == m_dyn_stats.flushes) { v33_dyn::to(patch, b->to); v33_dyn::clear(patch, patch + 1); } patch = nullptr;
		if (!m_prefetch_count) { auto &j = s.jump[(m_ip ^ Sreg(PS)) & 1023]; j.key = Sreg(PS) << 16 | m_ip; j.to = b->to; }
		if (m_icount < (int32_t)b->need) { m_dyn_stats.tails++; while (m_icount > 0) step_ref(); break; }
		for (int i = 0; i < 8; i++) s.r[i] = m_regs.w[i];
		for (int i = 0; i < 4; i++) s.seg[i] = s.win + (m_sregs[i] << 4);
		s.icount = m_icount; s.c = CF; s.nzv = uint32_t(SF) << 31 | uint32_t(ZF) << 30 | uint32_t(OF) << 28; s.res = m_ParityVal; s.aux = AF << 4;
		m_dyn_stats.enters++; const uint64_t fl = m_dyn_stats.flushes; ((void (*)(dyn_state *, void *))t.enter_)(&s, b->to);
		for (int i = 0; i < 8; i++) m_regs.w[i] = s.r[i];
		m_icount = s.icount; m_ip = s.ip; m_prefetch_count = s.prefetch; m_prefetch_reset = 0;
		m_CarryVal = s.c; m_SignVal = (int32_t)s.nzv >> 31; m_ZeroVal = !(s.nzv >> 30 & 1); m_OverVal = s.nzv >> 28 & 1; m_ParityVal = s.res; m_AuxVal = s.aux & 0x10;
		if (s.why == 1) { m_dyn_stats.steps++; m_dyn_stats.step_op[m_program->read_byte((PC()) & 0xfffff)]++; if (m_icount > 0) step_ref(); }
		else if (s.why && fl == m_dyn_stats.flushes) { patch = (uint32_t *)(uintptr_t)s.why; patch_f = fl; }
	}
	return m_slice - m_icount;
}
#undef F
#else
u8 *nec_space::share(size_t) { return nullptr; }
void nec_space::set_bank(int i, u8 *page) { bank[i] = page; }
int nec_common_device::execute_dyn(int cycles) { return execute_fast(cycles); }
#endif
