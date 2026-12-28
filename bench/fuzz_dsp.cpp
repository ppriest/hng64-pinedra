// SPDX-License-Identifier: GPL-3.0-or-later
// Random register accesses and DMA to the fast L7A1045 and to MAME's:  fuzz_dsp <cases> [seed]
#include "../src/sound/l7a1045.h"
#include <cstdlib>
#include <memory>

static uint32_t rng;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

int main(int argc, char **argv)
{
	const uint32_t cases = argc > 1 ? atoi(argv[1]) : 1000; rng = (argc > 2 ? atoi(argv[2]) : 1) * 2654435761u | 1;
	std::vector<u8> rom(0x1000000); for (auto &x : rom) x = rnd() >> 9;
	uint64_t samples = 0, loud = 0, ram = 0, rd = 0, dma = 0;
	for (uint32_t c = 0; c < cases; c++)
	{
		s64 now = rnd() % 1000000; sched sa, sb; sa.m_now = sb.m_now = [&] { return now; };
		int qa = 0, qb = 0;
		auto a = std::make_unique<l7a1045>(sa, rom.data(), [&](int s) { qa = s; }), b = std::make_unique<l7a1045>(sb, rom.data(), [&](int s) { qb = s; });
		a->m_fast = false; a->set_start(now); b->set_start(now);
		auto wr = [&](offs_t o, u16 d, u16 m) { a->write(o, d, m); b->write(o, d, m); };
		auto fail = [&](const char *what, int k) { printf("case %u step %d: %s DIFFER\n", c, k, what); return 1; };
		const uint32_t voices = 1 + rnd() % 32, types = rnd() % 3, quiet = rnd() % 2;
		for (int k = 0; k < 600; k++)
		{
			now += rnd() % 3 ? rnd() % 300 : rnd() % 20000;
			while (sa.fire_one(now)) {} while (sb.fire_one(now)) {}
			if (qa != qb) return fail("DMA requests", k);
			const uint32_t what = rnd() % 16;
			if (what < 11)
			{
				static const u8 often[] = { 0, 0, 1, 1, 2, 3, 4, 4, 5, 6, 7, 7 };
				const int reg = often[rnd() % sizeof often], v = rnd() % voices;
				wr(0, reg << 8 | v, 0xffff);
				// the three halves of the register, from the top one as the games do or in any order
				uint64_t d = (uint64_t)rnd() << 24 ^ rnd();
				if (reg == 0) d = (uint64_t)(types == 0 ? 1 : types == 1 ? 0 : rnd() % 3) << 36 | (uint64_t)(rnd() % 2 ? rnd() & 0xffff : rnd() & 0xffffff) << 12;
				if (reg == 1) d = (uint64_t)(rnd() & 1) << 40 | (uint64_t)(rnd() % 2 ? rnd() & 0x1ffff : rnd() & 0xffffff) << 12 | (rnd() & 0x3fff);
				if (reg == 4 || reg == 6) d = (uint64_t)(rnd() & 0xffff) << 16 | (quiet ? rnd() % 64 : rnd() & 0xffff);
				ram += reg == 0 && types == 1;
				for (int h = 2; h >= 0; h--) { const int half = rnd() % 8 ? h : rnd() % 3; if (rnd() % 12) wr(2 + half * 2, d >> (half * 16), 0xffff); }
				if (reg == 0 || rnd() % 4 == 0) wr(8, 0x100, 0xffff);
			}
			else if (what < 14)
			{
				wr(0, (rnd() % 8) << 8 | rnd() % voices, 0xffff);
				for (int h = 0; h < 3; h++) { rd++; if (a->read(2 + h * 2, 0xffff) != b->read(2 + h * 2, 0xffff)) return fail("register reads", k); }
			}
			else if (what == 14) wr(8, rnd() & 0xffff, 0xffff);
			else for (int n = rnd() % 40; n; n--)
			{
				dma++; now += rnd() % 6000;
				if (rnd() % 4) { const u16 d = rnd(); a->dma_w16_cb(d); b->dma_w16_cb(d); } else if (a->dma_r16_cb() != b->dma_r16_cb()) return fail("DMA reads", k);
			}
			if (rnd() % 10 == 0)
			{
				a->finish(); b->finish();
				if (a->m_out != b->m_out) return fail("samples", k);
				samples += a->m_out.size() / l7a1045::OUTPUTS; for (s32 v : a->m_out) loud += v != 0;
				a->discard(); b->discard();
			}
		}
	}
	printf("L7A1045 fuzz: MATCH, %u cases, %llu samples (%.1f of 10 outputs not 0), %llu register reads, %llu DMA words, %llu RAM voices set\n", cases, (unsigned long long)samples,
		double(loud) / samples, (unsigned long long)rd, (unsigned long long)dma, (unsigned long long)ram);
	return 0;
}
