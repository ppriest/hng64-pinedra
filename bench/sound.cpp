// SPDX-License-Identifier: GPL-3.0-or-later
// The sound board on a capture (tools/sound.py):
//   sound check <work/snd-set> [seconds] [divider]    the fast one beside MAME's core and mixer: every I/O access with its clock, the CPU's state and
//                                                     sound RAM every 10 ms, every output sample
//   sound time <work/snd-set> [paced] [seconds]       the fast one alone (REF=1: MAME's), the CPU time it takes; CPU=n runs it on that CPU at nice -10;
//                                                     NODYN=1, also with check: the V33's interpreter, not the recompiler
//                                                     SLICE=ms: a step (4; 1000 has to divide by it); MIX=n: the samples are mixed every n steps (1)
//                                                     PROF=1: samples of the pc on stderr, for bench/prof.py
#include "../src/sound/board.h"
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <string>
#include <time.h>
#ifdef __linux__
#include <sched.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <ucontext.h>
#endif

struct ev { s64 t; char k; uint32_t off, mask, data; };
static std::vector<ev> evs; static s64 start = -1, end;
static std::vector<u8> load(const std::string &p, size_t n)
{
	std::vector<u8> v(n); FILE *f = fopen(p.c_str(), "rb"); if (!f || fread(v.data(), 1, n, f) != n) { perror(p.c_str()); exit(1); } fclose(f); return v;
}
static void events(const std::string &p)
{
	FILE *f = fopen(p.c_str(), "r"); if (!f) { perror(p.c_str()); exit(1); }
	char l[128], k; double us; unsigned a, b, c;
	while (fgets(l, sizeof l, f))
	{
		a = b = c = 0; if (sscanf(l, "%c %lf %x %x %x", &k, &us, &a, &b, &c) < 2) continue;
		const s64 t = s64(us * 32 + 0.5); end = t;
		if (k == 'E' && a == 0x55aa && start < 0) start = t;
		if (start >= 0) evs.push_back({ t, k, a, b, c });
	}
	fclose(f);
}
static void apply(sound_board &b, const ev &e)
{
	if (e.k == 'E') b.soundcpu_enable_w(e.off);
	else if (e.k == 'W') { if (e.mask >> 16) b.main_comms_w(e.off & 12, e.data >> 16, e.mask >> 16); if (e.mask & 0xffff) b.main_comms_w((e.off & 12) + 2, e.data, e.mask); }
}
static double cpu() { timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

#if defined(__linux__) && defined(__arm__)
static uint32_t prof_pc[1 << 17]; static volatile uint32_t prof_n;
static void prof_hit(int, siginfo_t *, void *u) { if (prof_n < 1 << 17) prof_pc[prof_n++] = ((ucontext_t *)u)->uc_mcontext.arm_pc; }
static void prof_start()
{
	struct sigaction sa = {}; sa.sa_sigaction = prof_hit; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigaction(SIGPROF, &sa, nullptr);
	itimerval t = { { 0, 1000 }, { 0, 1000 } }; setitimer(ITIMER_PROF, &t, nullptr);
}
static void prof_report(const char *name)
{
	itimerval t = {}; setitimer(ITIMER_PROF, &t, nullptr); std::sort(prof_pc, prof_pc + prof_n); fprintf(stderr, "profile %s %u\n", name, unsigned(prof_n));
	for (uint32_t i = 0, j; i < prof_n; i = j) { for (j = i; j < prof_n && prof_pc[j] == prof_pc[i]; j++) { } fprintf(stderr, "c %08x %u\n", prof_pc[i], j - i); }
}
#else
static void prof_start() { }
static void prof_report(const char *) { }
#endif

int main(int argc, char **argv)
{
	if (argc < 3) return 2;
	const std::string d = argv[2]; const bool check = argv[1][0] == 'c', dyn = !getenv("NODYN");
	events(d + "/sound.txt"); const auto rom = load(d + "/samples.bin", 0x1000000), ram = load(d + "/sndram-0.bin", 0x200000);
	auto make = [&](bool fast, int div) { auto b = std::make_unique<sound_board>(rom.data()); memcpy(b->ram(), ram.data(), ram.size()); b->set_fast(fast, dyn); b->set_cpu_divider(div); b->power_on(start); return b; };
	if (check)
	{
		if (argc > 3) end = std::min(end, start + s64(atof(argv[3]) * 32e6));
		const int div = argc > 4 ? atoi(argv[4]) : 2;
		struct io { s64 t; char k; offs_t a; u16 m, d; bool operator==(const io &o) const { return t == o.t && k == o.k && a == o.a && m == o.m && d == o.d; } };
		std::vector<io> la, lb; uint64_t accesses = 0, samples = 0;
		auto a = make(false, div), b = make(true, div);
		a->m_io_log = [&](s64 t, char k, offs_t x, u16 m, u16 v) { la.push_back({ t, k, x, m, v }); };
		b->m_io_log = [&](s64 t, char k, offs_t x, u16 m, u16 v) { lb.push_back({ t, k, x, m, v }); };
		size_t e = 0; s64 loud = 0;
		for (s64 t = start; t < end;)
		{
			const s64 slice = t + 320000; const s64 to = e < evs.size() ? std::min(evs[e].t, slice) : slice;
			a->run_until(to); b->run_until(to); t = to;
			while (e < evs.size() && evs[e].t <= t) { apply(*a, evs[e]); apply(*b, evs[e]); e++; }
			if (to != slice && la.size() < 256) continue;
			const auto x = dyn ? a->cpu().plain() : a->cpu().get(), y = dyn ? b->cpu().plain() : b->cpu().get();
			const char *bad = la != lb ? "I/O" : memcmp(&x, &y, sizeof x) ? "CPU" : a->dsp().m_out != b->dsp().m_out ? "samples" : memcmp(a->ram(), b->ram(), 0x200000) ? "RAM" : a->time() != b->time() ? "time" : nullptr;
			if (bad)
			{
				printf("%s: %s DIFFER at %.4f s\n", argv[2], bad, (t - start) / 32e6);
				for (size_t i = 0; i < std::max(la.size(), lb.size()); i++) if (i >= la.size() || i >= lb.size() || !(la[i] == lb[i]))
				{
					for (auto *v : { &la, &lb }) if (i < v->size()) printf("  %s %zu: %lld %c %04X %04X %04X\n", v == &la ? "MAME" : "fast", i, (long long)(*v)[i].t, (*v)[i].k, (*v)[i].a, (*v)[i].m, (*v)[i].d);
					break;
				}
				return 1;
			}
			accesses += la.size(); samples += a->dsp().m_out.size() / l7a1045::OUTPUTS; for (s32 v : a->dsp().m_out) loud += v != 0;
			la.clear(); lb.clear(); a->dsp().discard(); b->dsp().discard();
		}
		printf("%s: MATCH, %.0f s at %d MHz, %llu I/O accesses, %llu samples of 10 outputs (%.0f%% not 0)\n", argv[2], (end - start) / 32e6, 32 / div, (unsigned long long)accesses,
			(unsigned long long)samples, 10.0 * loud / samples);
		return 0;
	}
	// time: flat out, then (seconds > 0) from the start of the heaviest stretch of that length at real speed, a millisecond at a time
	const double paced = argc > 3 ? atof(argv[3]) : 0; if (argc > 4) end = std::min(end, start + s64(atof(argv[4]) * 32e6));
#ifdef __linux__
	if (const char *c = getenv("CPU"))
	{
		cpu_set_t set; CPU_ZERO(&set); CPU_SET(atoi(c), &set); if (sched_setaffinity(0, sizeof set, &set)) perror("affinity");
		if (setpriority(PRIO_PROCESS, 0, -10)) perror("priority");
	}
#endif
	const int slice = getenv("SLICE") ? atoi(getenv("SLICE")) : 4, SEC = 1000 / slice; const s64 MS = 32000 * slice; std::vector<double> ms;     // SEC: steps a second
	const int mix = getenv("MIX") ? atoi(getenv("MIX")) : 1;             // the samples are mixed every so many steps
	auto step = [&](sound_board &b, size_t &e, s64 &t)
	{
		const s64 to = std::min(t + MS, end);
		while (t < to) { t = e < evs.size() ? std::min(evs[e].t, to) : to; b.run_until(t, false); while (e < evs.size() && evs[e].t <= t) apply(b, evs[e++]); }
		if ((to - start) / MS % mix == 0 || to == end) { b.run_until(to); b.dsp().discard(); }
	};
	auto print = [&](const char *how)
	{
		std::vector<double> sec; double all = 0;
		for (size_t i = 0; i + SEC <= ms.size(); i += SEC) { double x = 0; for (int k = 0; k < SEC; k++) x += ms[i + k]; sec.push_back(x); all += x; }
		if (sec.empty()) return;
		const double mean = all / sec.size(); std::sort(sec.begin(), sec.end()); std::vector<double> m = ms; std::sort(m.begin(), m.end());
		printf("%-18s %-9s %3zu s: CPU mean %5.1f%%, p95 second %5.1f%%, worst second %5.1f%%; p99 of a step %.2f ms, worst %.2f", argv[2], how, sec.size(), 100 * mean,
			100 * sec[size_t(.95 * (sec.size() - 1))], 100 * sec.back(), 1000 * m[size_t(.99 * (m.size() - 1))], 1000 * m.back());
	};
	const bool fast = !getenv("REF");
	{
		auto b = make(fast, 2); size_t e = 0;
		const bool prof = getenv("PROF"); if (prof) prof_start();
		for (s64 t = start; t < end;) { const double c = cpu(); step(*b, e, t); ms.push_back(cpu() - c); }
		if (prof) prof_report(argv[2]);
		print("flat out"); printf("\n"); fflush(stdout);
		const auto &q = b->cpu().m_dyn_stats; const double sec = (end - start) / 32e6;
		if (q.runs)
		{
			printf("    V33: %.0f slices a second, %.0f runs of translated code, %.0f of the slices' ends and %.0f instructions left to MAME's functions; %llu blocks, %llu + %llu KB, %llu flushes;", q.runs / sec, q.enters / sec, q.tails / sec, q.steps / sec, (unsigned long long)q.blocks, (unsigned long long)q.bytes >> 10, (unsigned long long)q.cold >> 10, (unsigned long long)q.flushes);
			std::vector<std::pair<uint32_t, int>> o; for (int i = 0; i < 256; i++) if (q.step_op[i]) o.push_back({ q.step_op[i], i }); std::sort(o.rbegin(), o.rend()); for (size_t i = 0; i < o.size() && i < 14; i++) printf(" %02X %.0f", o[i].second, o[i].first / sec); printf("\n"); fflush(stdout);
		}
	}
	const size_t n = size_t(paced * SEC); if (!n || n > ms.size()) return 0;
	double x = 0, most = 0; size_t at = 0;
	for (size_t i = 0; i < ms.size(); i++) { x += ms[i]; if (i >= n) x -= ms[i - n]; if (i + 1 >= n && x > most) { most = x; at = i + 1 - n; } }
	auto b = make(fast, 2); size_t e = 0; s64 t = start; for (size_t i = 0; i < at; i++) step(*b, e, t);
	ms.clear(); std::vector<double> late; const double t0 = now();
	for (size_t i = 0; i < n; i++)
	{
		for (double w; (w = t0 + i * 1e-3 * slice - now()) > 0;) { timespec q = { 0, long(w * 1e9) }; nanosleep(&q, nullptr); }
		const double c = cpu(); step(*b, e, t); ms.push_back(cpu() - c); late.push_back(now() - (t0 + (i + 1) * 1e-3 * slice));
	}
	print("paced"); std::sort(late.begin(), late.end());
	printf("; from %.0f s; done after its step: p99 %.2f, worst %.2f ms\n", double(at) / SEC, 1000 * late[size_t(.99 * (n - 1))], 1000 * late.back());
	return 0;
}
