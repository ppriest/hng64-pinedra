// SPDX-License-Identifier: GPL-3.0-or-later
// The L7A1045's voices, up to eight side by side in NEON. Included in l7a1045.cpp. The samples are as from sound_stream_update, to the bit:
//   (l * volume) >> 24      volume, 0 .. 255 * 65535, times 128 still fits, so it is one vqdmulh, (2 * a * b) >> 32
//   (freq * h) >> 15        MAME's product is taken to 32 bits, as vmul does
//   an envelope             max(v - n, min(v + n, target)), which holds still at the target
#include <arm_neon.h>

static constexpr int BLOCK = 64;                // samples at a time, a multiple of 8

// sample type 1: six bits signed, up by 4, 6, 8 or 10
static inline __attribute__((always_inline)) int16x8_t decode(int8x8_t d)
{
	const int8x8_t up = vadd_s8(vshl_n_s8(vand_s8(vmvn_s8(d), vdup_n_s8(3)), 1), vdup_n_s8(4));
	return vshlq_s16(vmovl_s8(vshr_n_s8(d, 2)), vmovl_s8(up));
}

// the voice's next n samples, before the filter; up to 7 more are written
void l7a1045::fetch(l7a1045_voice &v, int16_t *to, int n)
{
	if (v.sample_type > 1) { memset(to, 0, n * sizeof *to); }
	uint8_t raw[BLOCK + 8];
	const uint32_t start = v.start, step = v.step, first = start + v.pos, last = first + ((v.frac + (n - 1) * step) >> 12);
	if (last >= first && last < 0x1000000 && (v.end <= start || last < v.end))
	{
		uint32_t f = v.frac;                    // no loop and no end of the memory in these
		if (v.sample_type == 1 && step < 0x2000 && last < 0x1000000 - 32)
		{
			// eight are within 16 bytes: picked out by a table look-up
			static const uint16_t lane[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
			const uint16x8_t up = vmulq_n_u16(vld1q_u16(lane), uint16_t(step)); const u8 *p = m_rom + first;
			for (int j = 0; j < n; j += 8, f += 8 * step)
			{
				const uint8x16_t b = vld1q_u8(p + (f >> 12));
				const uint8x8_t at = vshr_n_u8(vshrn_n_u16(vaddq_u16(up, vdupq_n_u16(f & 0xfff)), 8), 4);
				vst1q_s16(to + j, decode(vreinterpret_s8_u8(vtbl2_u8(uint8x8x2_t{ { vget_low_u8(b), vget_high_u8(b) } }, at))));
			}
			v.pos = last - start; v.frac = ((v.frac + (n - 1) * step) & 0xfff) + step; return;
		}
		if (v.sample_type == 1) { const u8 *p = m_rom + first; for (int j = 0; j < n; j++, f += step) raw[j] = p[f >> 12]; }
		else if (v.sample_type == 0) for (int j = 0; j < n; j++, f += step) to[j] = ram_read_word((first + (f >> 12)) << 1);
		else f += n * step;
		v.pos = last - start; v.frac = ((f - step) & 0xfff) + step;
	}
	else
	{
		const uint32_t again = v.end - start - v.loop_start; const bool ends = v.end > start;
		uint32_t pos = v.pos, frac = v.frac;
		for (int j = 0; j < n; j++)
		{
			pos += frac >> 12; frac = (frac & 0xfff) + step;
			if (ends && start + pos >= v.end) pos = again;
			if (v.sample_type == 1) raw[j] = rom_read_byte(start + pos); else if (v.sample_type == 0) to[j] = ram_read_word((start + pos) << 1);
		}
		v.pos = pos; v.frac = frac;
	}
	if (v.sample_type == 1) for (int j = 0; j < n; j += 8) vst1q_s16(to + j, decode(vld1_s8((int8_t *)raw + j)));
}

struct env4 { int32x4_t v, target, step, pos; };
static inline __attribute__((always_inline)) void approach(env4 &e)
{
	e.pos = vaddq_s32(e.pos, e.step);
	const int32x4_t n = vshrq_n_s32(e.pos, 8);
	e.v = vmaxq_s32(vsubq_s32(e.v, n), vminq_s32(vaddq_s32(e.v, n), e.target));
	e.pos = vandq_s32(e.pos, vdupq_n_s32(0xff));
}

struct filter4 { env4 f; int32x4_t res, b, l; };
template <bool RES> static inline __attribute__((always_inline)) void filter(filter4 &x, const int16_t *in, int32_t *out)
{
	int32x4_t h = vsubq_s32(vsubq_s32(vmovl_s16(vld1_s16(in)), x.l), x.b);
	if (RES) h = vsraq_n_s32(h, vmulq_s32(x.res, x.b), 4);
	x.b = vsraq_n_s32(x.b, vmulq_s32(x.f.v, h), 15);
	x.l = vsraq_n_s32(x.l, vmulq_s32(x.f.v, x.b), 15);
	vst1q_s32(out, x.l);
}

// G: one or two sets of four voices, in[g] and out[g] with a sample of each voice in turn
template <int G, bool MOVING, bool RES> static void filters(filter4 *x, int16_t (*in)[4 * (BLOCK + 8)], int32_t (*out)[4 * (BLOCK + 8)], int from, int to)
{
	filter4 a = x[0], b = x[G - 1];
	for (int j = 4 * from; j < 4 * to; j += 4)
	{
		if (MOVING) { approach(a.f); if (G == 2) approach(b.f); }
		filter<RES>(a, in[0] + j, out[0] + j); if (G == 2) filter<RES>(b, in[1] + j, out[1] + j);
	}
	x[0] = a; if (G == 2) x[1] = b;
}

// one to eight voices, n samples up to BLOCK, with the changes that wait for these
void l7a1045::mix_many(const int *which, int count, s64 from, int n)
{
	s32 *out = &m_out[size_t(from - m_first) * OUTPUTS];
	struct split { int at, lane; ramp to; } env_split[2][32], flt_split[64]; int env_n[2] = {}, flt_n = 0;       // in the order of time
	auto add = [](split *s, int &c, split x) { int j = c++; for (; j && s[j - 1].at > x.at; j--) s[j] = s[j - 1]; s[j] = x; };
	alignas(16) int16_t in[2][4 * (BLOCK + 8)]; alignas(16) int32_t low[2][4 * (BLOCK + 8)], env[4 * (BLOCK + 8)], bus[OUTPUTS][BLOCK + 8];
	const int groups = count > 4 ? 2 : 1;
	static l7a1045_voice none[4];               // for the lanes left over: silent, not changed in a way that matters
	l7a1045_voice *v[8]; for (int i = 0; i < 8; i++) v[i] = i < count ? &m_voice[which[i]] : &none[i & 3];
	for (int i = 0; i < count; i++) if (v[i]->sample_type == 1)          // all eight's samples on the way before the first is used
	{
		const l7a1045_voice &o = *v[i]; const u8 *p = m_rom + ((o.start + o.pos) & 0xffffff);
		for (uint32_t k = 0, bytes = (n * o.step >> 12) + 32; k < bytes; k += 32) __builtin_prefetch(p + k);
	}
	filter4 x[2]; env4 vol[2]; bool flt_moving = false, res = false;
	for (int g = 0; g < groups; g++)
	{
		alignas(16) int16_t s[4][BLOCK + 8]; alignas(16) int32_t c[11][4];
		for (int k = 0; k < 4; k++)
		{
			l7a1045_voice &o = *v[g * 4 + k];
			if (g * 4 + k < count)
			{
				later &l = m_later[which[g * 4 + k]]; int done = 0, used = 0;
				for (; used < l.n && l.c[used].at < from + n; used++)
				{
					const change &c = l.c[used]; const int at = c.at - from;
					if (c.kind == change::ENV) add(env_split[g], env_n[g], { at, k, c.to });
					else if (c.kind == change::FLT) add(flt_split, flt_n, { at, g * 4 + k, c.to });
					else { if (at > done) fetch(o, s[k] + done, at - done); done = at; o.step = c.to.step; }
				}
				if (used) { for (int j = used; j < l.n; j++) l.c[j - used] = l.c[j]; l.n -= used; }
				if (n > done) fetch(o, s[k] + done, n - done);
			}
			else memset(s[k], 0, sizeof s[k]);
			c[0][k] = o.flt_freq; c[1][k] = o.flt_target; c[2][k] = o.flt_step; c[3][k] = o.flt_pos; c[4][k] = o.flt_resonance; c[5][k] = o.b; c[6][k] = o.l;
			c[7][k] = o.env_volume; c[8][k] = o.env_target; c[9][k] = o.env_step; c[10][k] = o.env_pos;
			flt_moving |= o.flt_freq != o.flt_target; res |= o.flt_resonance != 0;
		}
		for (int j = 0; j < n; j += 8) vst4q_s16(in[g] + 4 * j, int16x8x4_t{ { vld1q_s16(s[0] + j), vld1q_s16(s[1] + j), vld1q_s16(s[2] + j), vld1q_s16(s[3] + j) } });
		x[g] = { { vld1q_s32(c[0]), vld1q_s32(c[1]), vld1q_s32(c[2]), vld1q_s32(c[3]) }, vld1q_s32(c[4]), vld1q_s32(c[5]), vld1q_s32(c[6]) };
		vol[g] = { vld1q_s32(c[7]), vld1q_s32(c[8]), vld1q_s32(c[9]), vld1q_s32(c[10]) };
	}
	static constexpr decltype(&filters<1, false, false>) way[8] = { filters<1, false, false>, filters<1, false, true>, filters<1, true, false>, filters<1, true, true>,
		filters<2, false, false>, filters<2, false, true>, filters<2, true, false>, filters<2, true, true> };
	flt_moving |= flt_n > 0;
	const auto filter_all = way[(groups - 1) * 4 + flt_moving * 2 + res]; int done = 0;
	for (int i = 0; i < flt_n; i++)
	{
		const split &s = flt_split[i]; env4 &f = x[s.lane >> 2].f; const int k = s.lane & 3; l7a1045_voice &o = *v[s.lane];
		if (s.at > done) { filter_all(x, in, low, done, s.at); done = s.at; }
		f.v[k] = s.to.v; f.target[k] = o.flt_target = s.to.target; f.step[k] = o.flt_step = s.to.step; f.pos[k] = s.to.pos;
	}
	filter_all(x, in, low, done, n);

	uint32_t used = 3; memset(bus, 0, 2 * sizeof bus[0]);
	for (int g = 0; g < groups; g++)
	{
		int32x2_t lr[4]; int32_t send[4]; int to[4]; bool moving = env_n[g] > 0;
		for (int k = 0; k < 4; k++)
		{
			const l7a1045_voice &o = *v[g * 4 + k]; const bool real = g * 4 + k < count;
			const int32_t c[2] = { real ? o.l_volume << 7 : 0, real ? o.r_volume << 7 : 0 };
			lr[k] = vld1_s32(c); send[k] = o.send_level << 7;
			to[k] = real && o.send_level > 0 && (o.send_dest & 0xf) < 8 ? 2 + channel_remap[o.send_dest & 0xf] : -1;
			moving |= o.env_volume != o.env_target;
			if (to[k] >= 0 && !(used >> to[k] & 1)) { used |= 1u << to[k]; memset(bus[to[k]], 0, sizeof bus[0]); }
		}
		if (moving)
		{
			int j = 0; auto run = [&](int to) { env4 e = vol[g]; for (; j < 4 * to; j += 4) { approach(e); vst1q_s32(env + j, e.v); } vol[g] = e; };
			for (int i = 0; i < env_n[g]; i++)
			{
				const split &s = env_split[g][i]; l7a1045_voice &o = *v[g * 4 + s.lane]; run(s.at);
				vol[g].v[s.lane] = s.to.v; vol[g].target[s.lane] = o.env_target = s.to.target; vol[g].step[s.lane] = o.env_step = s.to.step; vol[g].pos[s.lane] = s.to.pos;
			}
			run(n);
		}
		else for (int k = 0; k < 4; k++) { lr[k] = vmul_n_s32(lr[k], v[g * 4 + k]->env_volume); send[k] *= v[g * 4 + k]->env_volume; }
		for (int j = 0; j < n; j += 4)
		{
			const int32x4x4_t l = vld4q_s32(low[g] + 4 * j);
			int32x4_t left = vld1q_s32(bus[0] + j), right = vld1q_s32(bus[1] + j);
			if (!moving)
			{
#define VOICE(k) left = vaddq_s32(left, vqdmulhq_lane_s32(l.val[k], lr[k], 0)); right = vaddq_s32(right, vqdmulhq_lane_s32(l.val[k], lr[k], 1)); \
	if (to[k] >= 0) vst1q_s32(bus[to[k]] + j, vaddq_s32(vld1q_s32(bus[to[k]] + j), vqdmulhq_n_s32(l.val[k], send[k])))
				VOICE(0); VOICE(1); VOICE(2); VOICE(3);
#undef VOICE
			}
			else
			{
				const int32x4x4_t e = vld4q_s32(env + 4 * j);
#define VOICE(k) left = vaddq_s32(left, vqdmulhq_s32(l.val[k], vmulq_lane_s32(e.val[k], lr[k], 0))); right = vaddq_s32(right, vqdmulhq_s32(l.val[k], vmulq_lane_s32(e.val[k], lr[k], 1))); \
	if (to[k] >= 0) vst1q_s32(bus[to[k]] + j, vaddq_s32(vld1q_s32(bus[to[k]] + j), vqdmulhq_s32(l.val[k], vmulq_n_s32(e.val[k], send[k]))))
				VOICE(0); VOICE(1); VOICE(2); VOICE(3);
#undef VOICE
			}
			vst1q_s32(bus[0] + j, left); vst1q_s32(bus[1] + j, right);
		}
		// the state back
		alignas(16) int32_t c[6][4];
		vst1q_s32(c[0], x[g].f.v); vst1q_s32(c[1], x[g].f.pos); vst1q_s32(c[2], x[g].b); vst1q_s32(c[3], x[g].l); vst1q_s32(c[4], vol[g].v); vst1q_s32(c[5], vol[g].pos);
		for (int k = 0; k < 4 && g * 4 + k < count; k++)
		{
			l7a1045_voice &o = *v[g * 4 + k];
			o.flt_freq = c[0][k]; o.flt_pos = flt_moving ? c[1][k] : (o.flt_pos + uint32_t(n) * o.flt_step) & 0xff; o.b = c[2][k]; o.l = c[3][k];
			o.env_volume = c[4][k]; o.env_pos = moving ? c[5][k] : (o.env_pos + uint32_t(n) * o.env_step) & 0xff;
		}
	}
	for (int j = 0; j < n; j++) vst1_s32(out + j * OUTPUTS, vadd_s32(vld1_s32(out + j * OUTPUTS), vset_lane_s32(bus[1][j], vld1_dup_s32(&bus[0][j]), 1)));
	for (int o = 2; o < OUTPUTS; o++) if (used >> o & 1) { s32 *p = out + o; for (int j = 0; j < n; j++, p += OUTPUTS) *p += bus[o][j]; }
}
