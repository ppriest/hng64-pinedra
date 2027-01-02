// SPDX-License-Identifier: GPL-3.0-or-later
// check_mcu_fast <iomcu.bin> [rounds] [seed]: every address of the ROM as an instruction, on random registers, flags and memory, by src/io/tlcs870/tlcs870_fast.cpp and by MAME's code.
// All state, the time and every port access have to be equal, after one instruction and after a run of up to 400 clocks
#include "../src/io/iomcu.h"
#define private public
#define protected public
#include "../src/io/tlcs870/tlcs870.h"
#undef private
#undef protected
#include <cstdlib>
#include <vector>
struct device : tlcs870_device
{
	std::vector<uint64_t> log; uint32_t salt = 0;
	device(const uint8_t *rom) : tlcs870_device(rom) { }
	uint8_t given(int k) { log.push_back(uint64_t(time()) << 16 | uint32_t(k)); return uint8_t((log.size() * 0x9e3779b1u + salt) >> 13); }
	uint8_t port_in(int p) override { return given(p); }
	uint8_t analog_in(int c) override { return given(c | 0x100); }
	void port_out(int p, uint8_t v) override { log.push_back(uint64_t(time()) << 16 | 0x8000u | uint32_t(p) << 8 | v); }
};
static uint64_t x; static uint32_t rnd() { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return uint32_t(x >> 16); }
static bool same(device &a, device &b)
{
	return !memcmp(a.m_ram, b.m_ram, sizeof a.m_ram) && a.m_pc.w.l == b.m_pc.w.l && a.m_sp.w.l == b.m_sp.w.l && a.m_F == b.m_F && a.m_RBS == b.m_RBS && a.m_time == b.m_time && a.m_IL == b.m_IL && a.m_EIR == b.m_EIR
		&& a.m_tc2_at == b.m_tc2_at && a.m_sio_at == b.m_sio_at && !memcmp(a.m_port_out_latch, b.m_port_out_latch, 8) && a.log == b.log;
}
int main(int c, char **v)
{
	static uint8_t rom[0x10000]; FILE *f = c > 1 ? fopen(v[1], "rb") : 0; if (!f || fread(rom, 1, sizeof rom, f) != sizeof rom) return 2; fclose(f);
	const int rounds = c > 2 ? atoi(v[2]) : 200; x = 0x9e3779b97f4a7c15ull * uint64_t((c > 3 ? atoi(v[3]) : 1) + 1);
	static device a(rom), b(rom); b.m_plain = true; long n = 0, fast = 0, bad = 0;
	for (int i = 0; i < rounds; i++) for (int pc = 0xc000; pc < 0xfff0; pc++)
	{
		a.reset(); b.reset(); a.log.clear(); b.log.clear(); a.salt = b.salt = rnd();
		for (unsigned k = 0x40; k < 0x240; k += 4) { const uint32_t w = rnd(); memcpy(a.m_ram + k, &w, 4); }
		for (unsigned k = 0xf80; k < 0x1000; k += 4) { const uint32_t w = rnd(); memcpy(a.m_ram + k, &w, 4); }
		a.m_RBS = rnd() & 15; const uint32_t how = rnd();
		for (int k = 0; k < 4; k++) if (how >> k & 1) { static const uint16_t base[4] = { 0x00, 0x40, 0xf80, 0xc000 }; const uint16_t w = uint16_t(base[rnd() & 3] + (rnd() & 0x7f)); memcpy(a.m_intram + a.m_RBS * 8 + 2 * k, &w, 2); }     // pointers, to registers of the chip too
		memcpy(b.m_ram, a.m_ram, sizeof a.m_ram); b.m_RBS = a.m_RBS; a.m_F = b.m_F = rnd() & 0xf0; a.m_sp.d = b.m_sp.d = how & 16 ? 0x100 + (rnd() & 0xff) : rnd() & 0xffff; a.m_pc.d = b.m_pc.d = a.m_addr = b.m_addr = uint32_t(pc);
		a.m_EIR = b.m_EIR = uint16_t(rnd()); a.m_IL = b.m_IL = how & 0x60 ? 0 : uint16_t(rnd()); if (how & 128) a.m_tc2_at = b.m_tc2_at = rnd() % 300;
		a.m_time = b.m_time = 0; const int64_t end = how & 256 ? 1 : 1 + rnd() % 400;
		a.run_until(end); b.run_until(end); n++; fast += a.m_fast[a.m_fast_at[pc - 0xc000]].kind > 0;
		if (!same(a, b) && bad++ < 10)
		{
			printf("at %04X (%02X %02X %02X %02X) to %lld: pc %04X %04X sp %04X %04X F %02X %02X time %lld %lld, ports %zu %zu\n", pc, rom[pc], rom[pc + 1], rom[pc + 2], rom[pc + 3], (long long)end, a.m_pc.w.l, b.m_pc.w.l,
			a.m_sp.w.l, b.m_sp.w.l, a.m_F, b.m_F, (long long)a.m_time, (long long)b.m_time, a.log.size(), b.log.size());
			for (size_t k = 0; k < sizeof a.m_ram; k++) if (a.m_ram[k] != b.m_ram[k]) { printf("  memory %03zX: %02X %02X\n", k, a.m_ram[k], b.m_ram[k]); break; }
			for (size_t k = 0; k < a.log.size() && k < b.log.size(); k++) if (a.log[k] != b.log[k]) { printf("  port access %zu: %llX %llX\n", k, (unsigned long long)a.log[k], (unsigned long long)b.log[k]); break; }
			if (a.m_IL != b.m_IL || a.m_EIR != b.m_EIR || a.m_RBS != b.m_RBS || a.m_tc2_at != b.m_tc2_at || a.m_sio_at != b.m_sio_at) printf("  IL %04X %04X EIR %04X %04X bank %d %d\n", a.m_IL, b.m_IL, a.m_EIR, b.m_EIR, a.m_RBS, b.m_RBS);
		}
	}
	printf("I/O MCU, decoded once against MAME's code: %s, %ld cases, %.0f%% of the addresses without MAME's code\n", bad ? "DIFFERS" : "MATCH", n, 100.0 * double(fast) / double(n)); return bad != 0;
}
