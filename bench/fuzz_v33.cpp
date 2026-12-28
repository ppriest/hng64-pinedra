// SPDX-License-Identifier: GPL-3.0-or-later
// Random code through the fast V33 core and MAME's:  fuzz_v33 <cases> [seed]
#include "../src/sound/nec_core.h"
#include <cstdlib>
#include <vector>

static uint32_t rng;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

struct core : nec_common_device
{
	std::vector<uint32_t> log; uint32_t left_to_int = 0, io = 0;
	core(nec_space &s) : nec_common_device(s) {}
	uint32_t in(uint32_t a, uint32_t k) { log.push_back(k << 28 | (cycles_run() & 0xfff) << 16 | (a & 0xffff)); if (++io % 5 == 0) set_int_line(1); if (io % 7 == 0) abort_slice(); return a * 40503 ^ io * 977; }
	u8 io_read_byte(offs_t a) override { return in(a, 1) >> 3; }
	u16 io_read_word(offs_t a) override { return in(a, 2) >> 3; }
	void io_write_byte(offs_t a, u8 v) override { in(a, 3); log.push_back(v); }
	void io_write_word(offs_t a, u16 v) override { in(a, 4); log.push_back(v); }
	int irq_acknowledge() override { return 0x40 + io % 3; }
};

int main(int argc, char **argv)
{
	const uint32_t cases = argc > 1 ? atoi(argv[1]) : 10000; uint32_t seed = (argc > 2 ? atoi(argv[2]) : 1) * 2654435761u | 1;
	std::vector<u8> ma(0x40000), mb(0x40000);
	uint64_t steps = 0; static uint32_t seen[256];
	rng = seed; for (auto &x : ma) x = rnd() >> 9;
	mb = ma;
	for (uint32_t c = 0; c < cases; c++)
	{
		seed = rng;
		nec_space sa, sb; for (int i = 0; i < 16; i++) { const uint32_t p = (rnd() % 4) << 16; sa.bank[i] = &ma[p]; sb.bank[i] = &mb[p]; }
		core a(sa), b(sb); a.m_fast = false; b.m_fast = true; a.device_reset(); b.device_reset();
		nec_common_device::state s = a.get();
		for (auto &x : s.w) x = rnd() % 4 ? rnd() >> 7 : rnd() % 5 - 2;
		for (auto &x : s.sregs) x = rnd() >> 5;
		s.ip = rnd() % 8 ? rnd() >> 3 : rnd() % 40 - 20;
		s.sign = rnd() % 3 - 1; s.aux = rnd() & 0x10; s.over = rnd() & 0x80; s.zero = rnd() % 2; s.carry = rnd() & 0x100; s.parity = rnd() & 255;
		s.ifl = rnd() & 1; s.df = rnd() % 4 == 0; s.tf = rnd() % 16 == 0; s.no_int = rnd() % 8 == 0; s.prefetch = rnd() % 7;
		a.set(s); b.set(s); if (rnd() % 4 == 0) { a.set_int_line(1); b.set_int_line(1); }
		// code: common opcodes more often than random bytes, short jumps
		uint32_t at = ((s.sregs[1] << 4) + s.ip) & 0xfffff;
		for (int i = 0; i < 80; i++)
		{
			u8 v = rnd() >> 11; if (rnd() % 3 == 0) { static const u8 often[] = { 0x8b, 0x89, 0x8a, 0x88, 0x26, 0x2e, 0x36, 0x3e, 0x74, 0x75, 0x72, 0xe2, 0xeb, 0x80, 0x83, 0x81, 0xf3, 0xf2, 0xa4, 0xa5, 0xab, 0xec, 0xee, 0xef, 0xed, 0x9d, 0xcf, 0x8e, 0x17, 0x1f, 0xd1, 0xd3, 0xc1, 0xf6, 0xf7, 0xff, 0xfe, 0xe8, 0xc3 }; v = often[rnd() % sizeof often]; }
			sa.write_byte((at + i) & 0xfffff, v); sb.write_byte((at + i) & 0xfffff, v);
		}
		seen[sa.read_byte(at)]++;
		for (int k = 0; k < (argc > 4 ? 1 : argc > 3 ? 200 : 24); k++)
		{
			const int n = argc > 4 ? atoi(argv[4]) : k < 12 || argc > 3 ? 1 : 1 + rnd() % 200;
			static std::vector<u8> was; static nec_common_device::state ws; const uint32_t wio = a.io; if (getenv("SHRINK")) { was = ma; ws = a.get(); }
			const int ra = a.execute_run(n), rb = b.execute_run(n); steps++;
			const auto x = a.get(), y = b.get();
			bool same = ra == rb && !memcmp(&x, &y, sizeof x) && a.log == b.log;
			if (argc > 4 || k == (argc > 3 ? 199 : 23) || !same) for (size_t i = 0; i < ma.size(); i++) if (ma[i] != mb[i]) { printf("memory %05zX: %02X %02X\n", i, ma[i], mb[i]); same = false; break; }
			if (!same)
			{
				printf("case %u, run %d of %d clocks: used %d and %d; I/O %zu and %zu\ncode", c, k, n, ra, rb, a.log.size(), b.log.size());
				for (int i = 0; i < 24; i++) printf(" %02X", sa.read_byte((at + i) & 0xfffff));
				const uint32_t *p = (const uint32_t *)&x, *q = (const uint32_t *)&y, *o = (const uint32_t *)&s;
				printf("\nat %04X:%04X ", x.sregs[1], x.ip); for (int i = -8; i < 4; i++) printf(" %02X", sa.read_byte(((x.sregs[1] << 4) + x.ip + i) & 0xfffff)); printf("\nword: start, MAME, fast\n"); for (size_t i = 0; i < sizeof x / 4; i++) printf("%2zu: %08X %08X %08X%s\n", i, o[i], p[i], q[i], p[i] != q[i] ? " <--" : "");
				if (was.size()) for (int m = 1; m <= n; m++)
				{
					ma = mb = was; a.set(ws); b.set(ws); a.io = b.io = wio; a.log.clear(); b.log.clear();
					uint32_t cs = 0, ip = 0; { core t(sa); auto w = was; t.set(ws); t.io = wio; int u = 0; t.m_fast = false; while (u < m) { const auto q = t.get(); cs = q.sregs[1]; ip = q.ip; u += t.execute_run(1); } ma = w; }
					const int r1 = a.execute_run(m), r2 = b.execute_run(m); const auto x = a.get(), y = b.get();
					if (r1 == r2 && !memcmp(&x, &y, sizeof x) && ma == mb) continue;
					printf("shortest: %d clocks, used %d and %d; about %04X:%04X, code there", m, r1, r2, cs, ip); for (int i = 0; i < 8; i++) printf(" %02X", sa.read_byte(((cs << 4) + ip + i) & 0xfffff));
					const uint32_t *p = (const uint32_t *)&x, *q = (const uint32_t *)&y, *o = (const uint32_t *)&ws;
					printf("\n"); for (size_t i = 0; i < sizeof x / 4; i++) printf("%2zu: %08X %08X %08X%s\n", i, o[i], p[i], q[i], p[i] != q[i] ? " <--" : ""); break;
				}
				return 1;
			}
			if (x.halted) break;
			if (rnd() % 16 == 0) { a.set_int_line(1); b.set_int_line(1); }
		}
	}
	int none = 0; for (uint32_t x : seen) none += !x;
	printf("V33 fuzz: MATCH, %u cases, %llu runs, %d opcodes not used first\n", cases, (unsigned long long)steps, none);
	return 0;
}
