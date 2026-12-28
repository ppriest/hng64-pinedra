// SPDX-License-Identifier: GPL-3.0-or-later
// Random code through the V33 recompiler and MAME's core, on ARM:  fuzz_dyn <cases> [seed]
// MAME's runs one instruction at a time, and stops the stretch before one that the comparison cannot cover: REP and HLT, whose clocks depend on
// where the slice ends, and memory operands that are registers, which use the last address of an earlier instruction. Nor flags
// loaded with the trap bit: MAME then does the next instruction, whatever it is, inside that one. Nor what takes
// no clocks: undefined ones, which a slice of one clock does not stop after.
#include "../src/sound/nec_core.h"
#include <cstdlib>
#include <vector>

static uint32_t rng;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

struct core : nec_common_device
{
	std::vector<uint32_t> log; uint32_t io = 0, total = 0; nec_space &sp;
	explicit core(nec_space &s) : nec_common_device(s), sp(s) {}
	uint32_t in(uint32_t a, uint32_t k)
	{
		log.push_back(k << 28 | (a & 0xffff)); log.push_back(total + cycles_run()); if (++io % 5 == 0) set_int_line(1); if (io % 7 == 0) abort_slice();
		if (io % 11 == 0) sp.set_bank(io / 11 % 16, sp.bank[(io / 11 + 5) % 16]);
		return a * 40503 ^ io * 977;
	}
	u8 io_read_byte(offs_t a) override { return in(a, 1) >> 3; }
	u16 io_read_word(offs_t a) override { return in(a, 2) >> 3; }
	void io_write_byte(offs_t a, u8 v) override { in(a, 3); log.push_back(v); }
	void io_write_word(offs_t a, u16 v) override { in(a, 4); log.push_back(v); }
	int irq_acknowledge() override { return 0x40 + io % 3; }
	uint32_t run(int n) { const uint32_t u = execute_run(n); total += u; return u; }
	bool covered()
	{
		const auto s = get(); uint32_t cs = s.sregs[1] << 4; uint16_t a = s.ip; auto word = [&](uint32_t at) { return sp.read_byte(at) | sp.read_byte(at + 1) << 8; };
		const bool taken = s.pending && s.ifl && !s.no_int; if (taken) { const uint32_t v = (0x40 + io % 3) * 4; a = word(v); cs = word(v + 2) << 4; }      // the interrupt comes first, in the same step
		auto next = [&] { return sp.read_byte((cs + a++) & 0xfffff); }; u8 op = next();
		while (op == 0x26 || op == 0x2e || op == 0x36 || op == 0x3e) op = next();
		if (op == 0x64 || op == 0x65 || op == 0xf2 || op == 0xf3 || op == 0x62 || op == 0xf0 || op == 0xf4) return false;
		if (taken && op == 0x9d) { if (s.ip & 0x100) return false; } else if (!taken && (op == 0x9d || op == 0xcf)) { const uint32_t f = ((s.sregs[2] << 4) + ((s.w[4] + (op == 0xcf ? 4 : 0)) & 0xffff)); if (sp.read_byte((f + 1) & 0xfffff) & 1) return false; }
		const u8 m = next(); if (m >= 0xc0 && (op == 0xc4 || op == 0xc5 || (op == 0xff && ((m >> 3 & 7) == 3 || (m >> 3 & 7) == 5)))) return false;
		const int g = m >> 3 & 7; if ((op == 0x8c && g > 3) || (op == 0xfe && g > 1) || (op == 0xff && g == 7) || ((op == 0xf6 || op == 0xf7) && g == 1)) return false;
		return op != 0x0f;
	}
};
struct st { uint16_t v[16]; uint32_t f, p; };
static st view(core &c)
{
	static const auto even = [](uint8_t x) { return !(__builtin_popcount(x) & 1); }; const auto s = c.get(); st r = {};
	memcpy(r.v, s.w, 16); memcpy(r.v + 8, s.sregs, 8); r.v[12] = s.ip;
	r.f = (s.carry != 0) | even(s.parity) << 2 | (s.aux != 0) << 4 | (s.zero == 0) << 6 | (s.sign < 0) << 7 | s.tf << 8 | s.ifl << 9 | s.df << 10 | (s.over != 0) << 11 | s.mf << 15 | s.no_int << 16 | s.halted << 17; r.p = s.pending << 8 | s.prefetch; return r;
}

static u8 ma[0x40000], start[0x40000]; static u8 *mb; static uint64_t instructions;
static uint64_t enters, tails, steps, blocks, hits, flushes, skipped;
// one case; limit: the clocks of its last stretch, for finding the first instruction that differs
static bool one(uint32_t seed, int upto, int limit, bool say, int &at_k, int &at_n)
{
	rng = seed; memcpy(ma, start, sizeof ma); memcpy(mb, start, sizeof ma);
	static nec_space sb; static bool made; if (!made) { mb = sb.share(0x40000); made = true; if (!mb) { perror("window"); exit(1); } memcpy(mb, start, sizeof ma); sb.top_wraps = true; }
	nec_space sa; sa.top_wraps = true; for (int i = 0; i < 16; i++) { const uint32_t p = (rnd() % 4) << 16; sa.bank[i] = ma + p; sb.set_bank(i, mb + p); }
	static core *pb; if (!pb) pb = new core(sb); core a(sa), &b = *pb; if (sb.code_moved) sb.code_moved(); b.log.clear(); b.io = b.total = 0; b.set_nmi_line(0); a.m_fast = false; b.m_fast = b.m_dyn = true; a.device_reset(); b.device_reset(); b.m_dyn_stats = {};
	nec_common_device::state s = a.get();
	for (auto &x : s.w) x = rnd() % 4 ? rnd() >> 7 : rnd() % 5 - 2; for (auto &x : s.sregs) x = rnd() >> 5; s.ip = rnd() % 8 ? rnd() >> 3 : rnd() % 40 - 20;
	s.sign = rnd() % 3 - 1; s.aux = rnd() & 0x10; s.over = rnd() & 0x80; if (rnd() & 1) s.w[1] = (s.w[1] & 0xff00) | rnd() % 18; s.zero = rnd() % 2; s.carry = rnd() & 0x100; s.parity = rnd() & 255; s.ifl = rnd() & 1; s.df = rnd() % 4 == 0; s.no_int = rnd() % 8 == 0; s.prefetch = rnd() % 7;
	a.set(s); b.set(s); if (rnd() % 4 == 0) { a.set_int_line(1); b.set_int_line(1); }
	const uint32_t at = ((s.sregs[1] << 4) + s.ip) & 0xfffff; const bool loop = rnd() & 1;
	for (int i = 0; i < 80; i++)
	{
		static const u8 often[] = { 0x8b, 0x89, 0x8a, 0x88, 0x26, 0x2e, 0x36, 0x3e, 0x74, 0x75, 0x72, 0x73, 0x76, 0x77, 0x7c, 0x7d, 0x7e, 0x7f, 0x79, 0xe2, 0xe3, 0xe0, 0xeb, 0x80, 0x83, 0x81, 0x83, 0xa5, 0xab, 0xad, 0xec, 0xee, 0xef, 0xed, 0xe7, 0xe5, 0x9d, 0xcf, 0x8e, 0x07, 0x06, 0x1e, 0x1f,
			0xd1, 0xd3, 0xd3, 0xd2, 0xd7, 0xc1, 0xd0, 0xc0, 0xf6, 0xf7, 0xf7, 0xf6, 0xff, 0xfe, 0xe8, 0xc3, 0x9a, 0xcb, 0x03, 0x2a, 0x0b, 0x32, 0x3b, 0x3a, 0x1b, 0x13, 0x12, 0x40, 0x49, 0x4e, 0x51, 0x59, 0x5a, 0xc4, 0xbb, 0xb4, 0xa1, 0xa0, 0xa3, 0xc7, 0xc6, 0x8c, 0x87, 0x86, 0x95, 0x24, 0x2d, 0x15, 0x1d, 0xf8, 0xf9, 0xf5, 0xfb, 0xfa, 0x8d };
		const u8 v = rnd() % 5 < 3 ? often[rnd() % sizeof often] : rnd() % 4 ? rnd() >> 11 : rnd() % 9 - 4;
		sa.write_byte((at + i) & 0xfffff, v); sb.write_byte((at + i) & 0xfffff, v);
	}
	if (loop) { static const u8 j[2] = { 0xeb, (u8)-80 }; for (int i = 0; i < 2; i++) { sa.write_byte((at + 78 + i) & 0xfffff, j[i]); sb.write_byte((at + 78 + i) & 0xfffff, j[i]); } }
	bool same = true; int k = 0;
	for (; k < 24 && k <= upto && same; k++)
	{
		int n = k < 4 ? 1 + rnd() % 8 : 1 + rnd() % 900; at_k = k; at_n = n; if (k == upto && limit) n = limit;
		const uint32_t t0 = a.total; bool stop = false; uint32_t cs = 0, ip = 0; uint8_t was[10] = {}; nec_common_device::state w0 = a.get();
		while (a.total - t0 < (uint32_t)n) { if (!a.covered()) { stop = true; break; } const auto q = a.get(); cs = q.sregs[1]; ip = q.ip; if (say) { w0 = q; for (int i = 0; i < 10; i++) was[i] = sa.read_byte(((cs << 4) + ((ip + i) & 0xffff)) & 0xfffff); } a.run(1); instructions++; if (a.halted()) break; }
		while (b.total < a.total) b.run(a.total - b.total);
		const st x = view(a), y = view(b); same = a.total == b.total && !memcmp(&x, &y, sizeof x) && a.log == b.log; const bool last = k == 23 || k == upto || stop || a.halted() || !same;
		if (same && memcmp(ma, mb, sizeof ma)) for (size_t i = 0; i < sizeof ma; i++) if (ma[i] != mb[i]) { if (say) printf("memory %05zX: %02X, recompiled %02X\n", i, ma[i], mb[i]); same = false; break; }
		if (!same && say)
		{
			printf("run %d of %d clocks: %u and %u; I/O %zu and %zu\nlast at %04X:%04X, code there", k, n, a.total, b.total, a.log.size(), b.log.size(), cs, ip); for (int i = 0; i < 10; i++) printf(" %02X", was[i]); printf("; before it CW %04X, prefetch %d, pending %d, IF %d", w0.w[1], w0.prefetch, w0.pending, w0.ifl);
			if (w0.pending) for (int v = 0x40; v < 0x43; v++) { const uint32_t o = sa.read_byte(v * 4) | sa.read_byte(v * 4 + 1) << 8, g = sa.read_byte(v * 4 + 2) | sa.read_byte(v * 4 + 3) << 8; printf("\ninterrupt %02X at %04X:%04X", v, g, o); for (int i = 0; i < 8; i++) printf(" %02X", sa.read_byte(((g << 4) + ((o + i) & 0xffff)) & 0xfffff)); }
			printf("\n      AW   CW   DW   BW   SP   BP   IX   IY   DS1  PS   SS   DS0  ip   flags    pending, prefetch\n"); for (const st *q : { &x, &y }) { printf("%s", q == &x ? "MAME " : "ours "); for (int i = 0; i < 13; i++) printf(" %04X", q->v[i]); printf(" %08X %08X\n", q->f, q->p); }
		}
		if (stop) skipped++; if (last) break;
		if (rnd() % 16 == 0) { a.set_int_line(1); b.set_int_line(1); }
	}
	const auto &q = b.m_dyn_stats; enters += q.enters; tails += q.tails; steps += q.steps; blocks += q.blocks; hits += q.hits; flushes += q.flushes; memcpy(start, ma, sizeof ma);
	return same;
}

int main(int argc, char **argv)
{
	const uint32_t cases = argc > 1 ? atoi(argv[1]) : 10000; rng = (argc > 2 ? atoi(argv[2]) : 1) * 2654435761u | 1; for (auto &x : start) x = rnd() >> 9;
	mb = start; static u8 was[sizeof start];
	for (uint32_t c = 0; c < cases; c++)
	{
		const uint32_t seed = rnd(); int k = 0, n = 0; memcpy(was, start, sizeof was);
		if (one(seed, 99, 0, false, k, n)) { rng = seed ^ 0x5bd1e995; if (!rng) rng = 1; continue; }
		const int bad = k, most = n; int t = 1; for (; t < most; t++) { memcpy(start, was, sizeof was); if (!one(seed, bad, t, false, k, n)) break; }
		memcpy(start, was, sizeof was); printf("case %u: ", c); one(seed, bad, t, true, k, n); return 1;
	}
	printf("V33 recompiler fuzz: MATCH, %u cases, %.1f M instructions; %llu blocks, run from the dispatcher %llu times, %llu ends of slices, %llu instructions left to MAME's functions, %llu writes to code, %llu flushes, %llu cases cut short\n", cases, instructions / 1e6,
		(unsigned long long)blocks, (unsigned long long)enters, (unsigned long long)tails, (unsigned long long)steps, (unsigned long long)hits, (unsigned long long)flushes, (unsigned long long)skipped);
}
