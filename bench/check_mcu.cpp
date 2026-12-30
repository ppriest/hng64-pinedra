// SPDX-License-Identifier: GPL-3.0-or-later
// check_mcu <work/mcu-set>: the I/O board on a capture (tools/mcu.py). Every access of its program to a port has to be MAME's, at the same clock.
// The VR4300's writes are done in MAME's order, which is not that of their times: MAME's MCU can be behind by a slice
#include "../src/io/iomcu.h"
#include "../src/io/tlcs870/tlcs870.h"
#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>
#include <time.h>

struct event { int64_t t; uint8_t k, a, b, e; uint32_t v; };
static std::vector<event> ev; static size_t at; static uint8_t dpram[0x800]; static bool bad; static uint64_t accesses; static int64_t command;

static void apply() { for (; at < ev.size() && (ev[at].k == 'W' || ev[at].k == 'C'); at++) { if (ev[at].k == 'C') { command = ev[at].t; continue; } const event &e = ev[at]; uint32_t a = (e.b & 1) << 10 | e.a << 2; for (int i = 0; i < 4; i++) if (e.e >> i & 1) dpram[a + 3 - i] = e.v >> 8 * i; } }
class traced : public tlcs870_device
{
public:
	traced(const uint8_t *rom) : tlcs870_device(rom) { }
	uint8_t latch[8] = { 0, 0, 0xff, 0xff, 0xff, 0xff, 0, 0 }, p7 = 0; uint32_t n = 0;
	uint8_t &shared() { return dpram[(p7 >> 2 & 3) << 9 | n]; }
	uint8_t take(char k, int a, int v)          // v < 0: a value from outside, taken from the capture
	{
		if (bad || at >= ev.size()) return 0xff;
		apply();
		if (at >= ev.size()) return 0xff;
		if (k == 'r' && a == 0) v = shared();
		// a read-modify-write of an output latch: MAME logged the read, here it stays inside
		if (k == 'w' && ev[at].k == 'r' && ev[at].a == a && ev[at].v == latch[a]) { at++; apply(); }
		if (k == 'w') latch[a] = uint8_t(v);
		const event &e = ev[at]; if (e.k != k || e.a != a || e.t != time() || (v >= 0 && e.v != uint32_t(v)))
		{
			auto s = get(); printf("access %zu at pc %04X, clock %lld: %c port %d %02X; MAME: %c port %d %02X at %lld\n", at, s.pc, (long long)time(), k, a, v & 0xff, e.k, e.a, e.v, (long long)e.t); bad = true;
		}
		at++; accesses++; return e.v;
	}
	uint8_t port_in(int p) override { return take('r', p, -1); }
	std::vector<event> adc; size_t adc_at = 0;
	uint8_t analog_in(int) override { while (adc_at < adc.size() && adc[adc_at].t < time()) adc_at++; return adc_at < adc.size() ? adc[adc_at].v : 0; }
	void port_out(int p, uint8_t v) override
	{
		take('w', p, v);
		if (p == 0) shared() = v;
		else if (p == 7) { uint8_t fell = p7 & ~v; p7 = v; if (fell & 1) n = 0; if (fell & 2) n = (n + 1) & 0x1ff; }
	}
};
int main(int c, char **v)
{
	if (c < 2) return 2;
	const std::string d = v[1]; std::vector<uint8_t> rom(0x10000);
	FILE *f = fopen((d + "/iomcu.bin").c_str(), "rb"); if (!f || fread(rom.data(), 1, rom.size(), f) != rom.size()) { perror(v[1]); return 1; } fclose(f);
	f = fopen((d + "/mcu.bin").c_str(), "rb"); if (!f) { perror(v[1]); return 1; }
	fseek(f, 0, SEEK_END); ev.resize(size_t(_ftelli64(f)) / 16); rewind(f); if (fread(ev.data(), 16, ev.size(), f) != ev.size()) return 1; fclose(f);
	const int64_t end = ev.back().t; traced m(rom.data()); m.reset(); size_t next = 0; uint64_t taken = 0; clock_t t0 = clock();
	std::vector<event> keep; for (auto &e : ev) (e.k == 'r' && e.a == 15 ? m.adc : keep).push_back(e);
	ev.swap(keep);
	std::vector<int64_t> irq, asked; for (auto &e : ev) { if (e.k == 'I') irq.push_back(e.t); if (e.k == 'C') asked.push_back(e.t); }
	keep.clear(); for (auto &e : ev) if (e.k != 'I') keep.push_back(e);
	ev.swap(keep); int64_t lag = 0;
	while (!bad && at < ev.size() && m.time() < end)
	{
		const bool due = next < irq.size() && irq[next] <= m.time() + 1000;
		m.run_until(due ? irq[next] : m.time() + 1000); if (!due) continue;
		apply(); if (command > irq[next]) { printf("interrupt %zu comes before its command\n", next); bad = true; }
		lag = std::max(lag, irq[next] - command); m.set_irq0(true); m.set_irq0(false); next++; taken++;
	}
	if (taken + 2 < asked.size()) { printf("%zu commands, %llu interrupts\n", asked.size(), (unsigned long long)taken); }
	printf("%s: %s, %.1f s, %llu port accesses, %llu commands, taken up to %.1f us after they were sent; %.0f s\n", v[1], bad ? "DIFFERS" : "MATCH", m.time() / 8e6, (unsigned long long)accesses, (unsigned long long)taken, lag / 8.0, double(clock() - t0) / CLOCKS_PER_SEC);
	return bad;
}
