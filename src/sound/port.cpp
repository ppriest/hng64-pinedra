// SPDX-License-Identifier: GPL-3.0-or-later
#include "port.h"
#include "board.h"
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

static sound_board *b; static bool guns;

uint8_t *snd_open(const uint8_t *samples, uint32_t rate_div)
{
	delete b; b = new sound_board(samples); b->set_fast(true); b->set_cpu_divider(int(rate_div)); return b->ram();
}
void snd_guns(bool on) { guns = on; }
void snd_reset(void) { b->power_on(0); }
// With mix every voice is mixed to the end even if there is no time left to run: snd_take needs it, and an event's run can pass t by an instruction
void snd_run(int64_t t, bool mix) { if (t > b->time()) b->run_until(t, mix); else if (mix) b->dsp().finish(); }
int64_t snd_time(void) { return b->time(); }
void snd_mail(const uint16_t to[2], uint16_t from[2])
{
	b->main_comms_w(0, to[0], 0xffff); b->main_comms_w(2, to[1], 0xffff);
	from[0] = b->main_comms_r(4); from[1] = b->main_comms_r(6);
}
void snd_event_now(const snd_event *e)
{
	uint16_t from[2]; snd_mail(e->mail, from);
	switch (e->what)
	{
	case SND_ON: b->ram_changed(); b->soundcpu_enable_w(0x55aa); break;
	case SND_OFF: b->soundcpu_enable_w(0xaa55); break;
	case SND_COMMAND: b->main_comms_w(8, 1, 0xffff); break;
	case SND_RAM: b->ram_changed(); break;
	}
}

// The cabinet has more speakers than two: a rear one and a subwoofer, or one in each gun (MAME: outputs 7 and 6, and in bbust2 2). Half of each goes to either side
int snd_take(const int32_t **s)
{
	enum { N = l7a1045::OUTPUTS };
	static std::vector<s32> out; const std::vector<s32> &from = b->dsp().m_out; const int n = int(from.size() / N); const s32 *p = from.data();
	out.resize(size_t(n) * 2); s32 *d = out.data();
#ifdef __ARM_NEON
	const int32x2_t third = vdup_n_s32(guns ? -1 : 0);
	for (int i = 0; i < n; i++, p += N, d += 2)
	{
		__builtin_prefetch(p + 64); const int32x2_t x = vld1_s32(p + l7a1045::L6028_OUT6);
		vst1_s32(d, vadd_s32(vld1_s32(p), vshr_n_s32(vadd_s32(vpadd_s32(x, x), vand_s32(vld1_dup_s32(p + l7a1045::L6028_OUT2), third)), 1)));
	}
#else
	for (int i = 0; i < n; i++, p += N, d += 2) { const s32 x = (p[l7a1045::L6028_OUT6] + p[l7a1045::L6028_OUT7] + (guns ? p[l7a1045::L6028_OUT2] : 0)) >> 1; d[0] = p[0] + x; d[1] = p[1] + x; }
#endif
	b->dsp().discard(); *s = out.data(); return n;
}
