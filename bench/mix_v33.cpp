// SPDX-License-Identifier: GPL-3.0-or-later
// What the sound CPU runs on a capture, for the recompiler:  mix_v33 <work/snd-set> [seconds]      (built with NEC_PROFILE, bench/build_mix.sh)
#include "../src/sound/board.h"
#include <algorithm>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_map>
extern void (*nec_profile)(const nec_common_device::state &s, const nec_space &m, int slice);
typedef nec_common_device::state st;
static const u8 *base; static uint64_t n, slices, slice_clk, shortslice[6], op[256], op2[256], blocks, plen[8], blen[65], code_w, wrod[2], ireq, reps, seg;
static std::unordered_map<uint32_t, uint64_t> heads; static std::map<uint32_t, uint64_t> opmod; static bool start = true; static uint32_t lastlin; static int len; static u8 codebyte[0x200000]; static uint8_t was[0x200000]; static uint64_t selfmod;
static bool ends(u8 o) { return (o >= 0x70 && o < 0x80) || (o >= 0xe0 && o < 0xf0) || o == 0x9a || o == 0xc2 || o == 0xc3 || (o >= 0xca && o <= 0xcf) || o == 0xff || o == 0xf4 || o == 0x9d || o == 0xfb; }
static void hook(const st &s, const nec_space &m, int slice)
{
	if (s.rep) { reps++; return; }
	uint32_t a = ((s.sregs[1] << 4) + s.ip) & 0xfffff; const u8 *p = m.bank[a >> 16] + (a & 0xffff); uint32_t ph = p - base; u8 o = *p;
	n++;
	if (slice) { slices++; slice_clk += slice; shortslice[slice < 32 ? 0 : slice < 100 ? 1 : slice < 300 ? 2 : slice < 1000 ? 3 : slice < 3000 ? 4 : 5]++; if (s.pending) ireq++; }
	bool brk = start || a != lastlin; lastlin = a;                   // refined below: next address unknown, so mark by opcode
	if (start) { blocks++; heads[ph << 3 | (s.prefetch & 7)]++; plen[s.prefetch & 7]++; if (len) blen[std::min(len, 64)]++; len = 0; } (void)brk;
	len++;
	for (int i = 0; i < 6; i++) if (ph + i < 0x200000) { if (codebyte[ph + i] && was[ph + i] != base[ph + i]) selfmod++; codebyte[ph + i] = 1; was[ph + i] = base[ph + i]; }
	if (o == 0x26 || o == 0x2e || o == 0x36 || o == 0x3e) { seg++; o = p[1]; p++; }
	op[o]++; if (o >= 0x80 && o < 0x84 || (o >= 0xd0 && o < 0xd4) || o == 0xc0 || o == 0xc1 || o >= 0xf6 && o != 0xf8 && (o & 0xfe) != 0xf8 || o == 0x0f || o == 0xf3 || o == 0xf2) opmod[o << 16 | (o == 0x0f || o == 0xf3 || o == 0xf2 ? p[1] : p[1] & 0xf8)]++;
	// odd word operands
	const bool modrm = (o < 0x40 && (o & 7) < 4 && (o & 1)) || o == 0x81 || o == 0x83 || o == 0x85 || o == 0x87 || o == 0x89 || o == 0x8b || o == 0x8c || o == 0x8e || o == 0xf7 || o == 0xff || o == 0xd1 || o == 0xc1 || o == 0xd3 || o == 0xc4 || o == 0xc5;
	if (modrm && p[1] < 0xc0)
	{
		const u8 x = p[1]; static const int A[8] = { 3, 3, 5, 5, 6, 7, 5, 3 }, B[8] = { 6, 7, 6, 7, -1, -1, -1, -1 }; int r = x & 7; uint32_t e = s.w[A[r]] + (B[r] >= 0 ? s.w[B[r]] : 0);
		if (x < 0x40) { if (r == 6) e = p[2] | p[3] << 8; } else if (x < 0x80) e += (int8_t)p[2]; else e += p[2] | p[3] << 8;
		wrod[e & 1]++;
	}
	start = ends(o);
}
struct ev { s64 t; char k; uint32_t off, mask, data; };
int main(int argc, char **argv)
{
	const std::string d = argv[1]; const double secs = argc > 2 ? atof(argv[2]) : 10; std::vector<ev> evs; s64 t0 = -1;
	auto load = [](const std::string &p, size_t n) { std::vector<u8> v(n); FILE *f = fopen(p.c_str(), "rb"); if (!f || fread(v.data(), 1, n, f) != n) exit(1); fclose(f); return v; };
	{ FILE *f = fopen((d + "/sound.txt").c_str(), "r"); char l[128], k; double us; unsigned a, b, c; while (fgets(l, sizeof l, f)) { a = b = c = 0; if (sscanf(l, "%c %lf %x %x %x", &k, &us, &a, &b, &c) < 2) continue; const s64 t = s64(us * 32 + .5); if (k == 'E' && a == 0x55aa && t0 < 0) t0 = t; if (t0 >= 0) evs.push_back({ t, k, a, b, c }); } fclose(f); }
	const auto rom = load(d + "/samples.bin", 0x1000000), ram = load(d + "/sndram-0.bin", 0x200000);
	sound_board b(rom.data()); memcpy(b.ram(), ram.data(), ram.size()); base = b.ram(); b.set_fast(false); b.set_cpu_divider(2); b.power_on(t0); nec_profile = hook;
	uint64_t ior = 0, iow = 0, bankw = 0; std::map<uint32_t, uint64_t> ports; b.m_io_log = [&](s64, char k, offs_t a, u16, u16) { (k == 'r' ? ior : iow)++; if (a >= 0x200) bankw++; ports[a]++; };
	size_t e = 0; const s64 end = t0 + s64(secs * 32e6);
	for (s64 t = t0; t < end;) { s64 to = e < evs.size() ? std::min(evs[e].t, end) : end; to = std::min<s64>(to, t + 320000); b.run_until(to); t = to; while (e < evs.size() && evs[e].t <= t) { const ev &x = evs[e++]; if (x.k == 'E') b.soundcpu_enable_w(x.off); else if (x.k == 'W') { if (x.mask >> 16) b.main_comms_w(x.off & 12, x.data >> 16, x.mask >> 16); if (x.mask & 0xffff) b.main_comms_w((x.off & 12) + 2, x.data, x.mask); } } b.dsp().discard(); }
	printf("== %s: %.0f s, %.2f M instructions/s, %llu slices/s of %llu clocks, with an interrupt %llu/s; slices <32,100,300,1000,3000: ", argv[1], secs, n / secs / 1e6, (unsigned long long)(slices / secs), (unsigned long long)(slice_clk / slices), (unsigned long long)(ireq / secs));
	for (auto x : shortslice) printf("%.1f%% ", 100. * x / slices);
	printf("\nREP continued %llu/s, prefixes %.1f%%, words at even/odd %.1f%%/%.2f%% of instructions, code bytes %d K, changed after they ran %llu\nboard I/O reads %.0f/s writes %.0f/s, bank writes %llu in all\n", (unsigned long long)(reps / secs), 100. * seg / n, 100. * wrod[0] / n, 100. * wrod[1] / n, int(std::count(codebyte, codebyte + 0x200000, 1) >> 10), (unsigned long long)selfmod, ior / secs, iow / secs, (unsigned long long)bankw);
	printf("blocks: %zu different (with the prefetch count), %.1f instructions; prefetch count at the start:", heads.size(), double(n) / blocks); for (auto x : plen) printf(" %.1f%%", 100. * x / blocks);
	std::vector<uint64_t> h; for (auto &x : heads) h.push_back(x.second); std::sort(h.rbegin(), h.rend()); uint64_t c = 0; printf("; the first 10/50/200/500 are"); for (size_t i = 0; i < h.size(); i++) { c += h[i]; if (i == 9 || i == 49 || i == 199 || i == 499) printf(" %.0f%%", 100. * c / blocks); }
	std::vector<std::pair<uint64_t, uint32_t>> o; for (int i = 0; i < 256; i++) if (op[i]) o.push_back({ op[i], (uint32_t)i }); std::sort(o.rbegin(), o.rend()); printf("\nopcodes:"); double cu = 0; for (auto &x : o) { cu += 100. * x.first / n; if (x.first * 400 > n) printf(" %02X %.1f", x.second, 100. * x.first / n); }
	printf("\nrest: "); for (auto &x : o) if (x.first * 400 <= n) printf(" %02X", x.second); printf("\nwith ModRM:"); std::vector<std::pair<uint64_t, uint32_t>> q; for (auto &x : opmod) q.push_back({ x.second, x.first }); std::sort(q.rbegin(), q.rend()); for (size_t i = 0; i < q.size() && i < 40; i++) printf(" %02X/%02X %.2f", q[i].second >> 16, q[i].second & 255, 100. * q[i].first / n); printf("\n");
}
